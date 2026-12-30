#include "confine.h"
#include "apps.h"
#include "sandbox.h"
#include "text.h"

#include <array>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <linux/landlock.h>
#include <mutex>
#include <poll.h>
#include <spawn.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

namespace raven {

namespace {

int broker_socket = -1;
// Where a runtime hands its end to the process that keeps the brokers (see keep_brokers).
int keeper_socket = -1;
// The channel to the broker of the outermost confined runtime, handed by the runtime that started this one (see host_broker_channel).
int outer_socket = -1;
bool is_confined = false;
// The prefix the broker serves.
std::filesystem::path broker_prefix;

std::mutex &broker_lock()
{
	static std::mutex lock;
	return lock;
}

std::mutex &outer_lock()
{
	static std::mutex lock;
	return lock;
}

// Landlock's ruleset attribute as the newest kernels take it; older headers lack the scopes.
struct RulesetAttributes {
	uint64_t handled_access_fs = 0, handled_access_net = 0, scoped = 0;
};
constexpr uint64_t scope_abstract_unix_socket = 1ull << 0, scope_signal = 1ull << 1;
constexpr uint64_t fs_refer = 1ull << 13, fs_truncate = 1ull << 14, fs_ioctl_dev = 1ull << 15;
// The rights that apply to a file, rather than to what a folder holds.
constexpr uint64_t file_rights = LANDLOCK_ACCESS_FS_EXECUTE | LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_READ_FILE | fs_truncate | fs_ioctl_dev;
constexpr uint64_t read_rights = LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR;
constexpr uint64_t run_rights = read_rights | LANDLOCK_ACCESS_FS_EXECUTE;

enum : char { request_open = 'o', request_spawn = 's', request_address = 'a', request_host = 'h', request_change = 'c', request_link = 'l',
	request_host_for = 'f', request_notice = 'n', request_mail = 'm', request_mail_for = 'w',
	request_bridge = 'b', request_bridge_probe = 'p', request_tray = 't' };

bool send_message(int socket, const std::string &bytes, const std::vector<int> &descriptors)
{
	iovec data{const_cast<char *>(bytes.data()), bytes.size()};
	msghdr message{};
	message.msg_iov = &data;
	message.msg_iovlen = 1;
	std::vector<char> control(CMSG_SPACE(sizeof(int) * descriptors.size()));
	if (!descriptors.empty()) {
		message.msg_control = control.data();
		message.msg_controllen = control.size();
		auto *header = CMSG_FIRSTHDR(&message);
		header->cmsg_level = SOL_SOCKET;
		header->cmsg_type = SCM_RIGHTS;
		header->cmsg_len = CMSG_LEN(sizeof(int) * descriptors.size());
		std::memcpy(CMSG_DATA(header), descriptors.data(), sizeof(int) * descriptors.size());
	}
	ssize_t sent;
	do sent = ::sendmsg(socket, &message, MSG_NOSIGNAL); while (sent < 0 && errno == EINTR);
	return sent == ssize_t(bytes.size());
}

bool receive_message(int socket, std::string &bytes, std::vector<int> &descriptors)
{
	bytes.assign(1 << 16, '\0');
	iovec data{bytes.data(), bytes.size()};
	std::array<char, CMSG_SPACE(sizeof(int) * 64)> control{};
	msghdr message{};
	message.msg_iov = &data;
	message.msg_iovlen = 1;
	message.msg_control = control.data();
	message.msg_controllen = control.size();
	ssize_t received;
	do received = ::recvmsg(socket, &message, MSG_CMSG_CLOEXEC); while (received < 0 && errno == EINTR);
	if (received <= 0)
		return false;
	bytes.resize(size_t(received));
	descriptors.clear();
	for (auto *header = CMSG_FIRSTHDR(&message); header; header = CMSG_NXTHDR(&message, header))
		if (header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_RIGHTS) {
			const size_t count = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int);
			const auto *first = reinterpret_cast<const int *>(CMSG_DATA(header));
			descriptors.insert(descriptors.end(), first, first + count);
		}
	return true;
}

// An answer: a 64-bit value and an errno.
std::string answer(int64_t value, int error)
{
	std::string bytes(12, '\0');
	std::memcpy(bytes.data(), &value, 8);
	std::memcpy(bytes.data() + 8, &error, 4);
	return bytes;
}

// Asks a broker and waits for its answer, with the descriptors it sends back.
int64_t ask_on(int socket, std::mutex &lock, const std::string &request, const std::vector<int> &descriptors, std::vector<int> &returned)
{
	std::lock_guard guard(lock);
	std::string bytes;
	if (socket < 0 || !send_message(socket, request, descriptors) || !receive_message(socket, bytes, returned) || bytes.size() < 12) {
		errno = EACCES;
		return -1;
	}
	int64_t value;
	int error;
	std::memcpy(&value, bytes.data(), 8);
	std::memcpy(&error, bytes.data() + 8, 4);
	errno = error;
	return value;
}

int64_t ask(const std::string &request, const std::vector<int> &descriptors, std::vector<int> &returned)
{
	return ask_on(broker_socket, broker_lock(), request, descriptors, returned);
}

// The parts of a request, each ended by a zero, after its kind.
std::vector<std::string> request_parts(const std::string &bytes)
{
	std::vector<std::string> parts;
	for (size_t at = 1; at < bytes.size();) {
		const auto end = bytes.find('\0', at);
		parts.push_back(bytes.substr(at, end == bytes.npos ? bytes.npos : end - at));
		at = end == bytes.npos ? bytes.size() : end + 1;
	}
	return parts;
}

// The broker's checks: the grant the path needs, both before it is opened and for the file it turned out to be.
bool permitted(const std::filesystem::path &host, int flags)
{
	const auto access = sandbox().access(host);
	const bool write = (flags & O_ACCMODE) != O_RDONLY || (flags & (O_CREAT | O_TRUNC));
	if (write)
		return access == Sandbox::Access::write;
	return access == Sandbox::Access::read || access == Sandbox::Access::write || (access == Sandbox::Access::traverse && (flags & O_DIRECTORY));
}

void open_for(int socket, const std::string &bytes)
{
	int32_t flags;
	uint32_t mode;
	std::memcpy(&flags, bytes.data() + 1, 4);
	std::memcpy(&mode, bytes.data() + 5, 4);
	const std::filesystem::path host(bytes.substr(9));
	flags &= ~O_PATH;
	if (!host.is_absolute() || !permitted(host, flags)) {
		send_message(socket, answer(-1, EACCES), {});
		return;
	}
	const int descriptor = ::open(host.c_str(), flags | O_CLOEXEC | O_NOCTTY, mode_t(mode));
	if (descriptor < 0) {
		send_message(socket, answer(-1, errno), {});
		return;
	}
	// The file opened must be the granted one, whatever a link swapped meanwhile.
	char real[4096];
	const auto length = ::readlink(("/proc/self/fd/" + std::to_string(descriptor)).c_str(), real, sizeof(real) - 1);
	if (length <= 0 || !permitted(std::string(real, size_t(length)), flags)) {
		::close(descriptor);
		send_message(socket, answer(-1, EACCES), {});
		return;
	}
	send_message(socket, answer(0, 0), {descriptor});
	::close(descriptor);
}

// A folder made, a file or folder removed, or one renamed, on host paths the sandbox grants for writing: the operation, then each path
// ended by a zero.
void change_for(int socket, const std::string &bytes)
{
	const char operation = bytes[1];
	std::vector<std::filesystem::path> paths;
	for (size_t at = 2; at < bytes.size();) {
		const auto end = bytes.find('\0', at);
		if (end == bytes.npos)
			break;
		paths.emplace_back(bytes.substr(at, end - at));
		at = end + 1;
	}
	const size_t wanted = operation == 'm' ? 2 : 1;
	bool allowed = paths.size() == wanted;
	for (const auto &path : paths)
		allowed = allowed && path.is_absolute() && sandbox().access(path) == Sandbox::Access::write &&
			sandbox().access(path.parent_path()) == Sandbox::Access::write;
	if (!allowed) {
		send_message(socket, answer(-1, EACCES), {});
		return;
	}
	int result = -1;
	switch (operation) {
	case 'd': result = ::mkdir(paths[0].c_str(), 0777); break;
	case 'u': result = ::unlink(paths[0].c_str()); break;
	case 'r': result = ::rmdir(paths[0].c_str()); break;
	case 'm': result = ::rename(paths[0].c_str(), paths[1].c_str()); break;
	default: errno = EINVAL; break;
	}
	send_message(socket, answer(result, result ? errno : 0), {});
}

// Starts a program outside the confinement, with no signal blocked or ignored: 0, or the error.
int spawn_outside(pid_t &child, const posix_spawn_file_actions_t &actions, std::vector<std::string> arguments, int flags = 0)
{
	posix_spawnattr_t attributes;
	posix_spawnattr_init(&attributes);
	sigset_t none, all;
	sigemptyset(&none);
	sigfillset(&all);
	posix_spawnattr_setsigmask(&attributes, &none);
	posix_spawnattr_setsigdefault(&attributes, &all);
	posix_spawnattr_setflags(&attributes, short(POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF | flags));
	std::vector<char *> argv;
	for (auto &argument : arguments)
		argv.push_back(argument.data());
	argv.push_back(nullptr);
	const int status = ::posix_spawn(&child, argv[0], &actions, &attributes, argv.data(), environ);
	posix_spawnattr_destroy(&attributes);
	return status;
}

void spawn_for(int socket, const std::string &bytes, std::vector<int> &descriptors)
{
	// The arguments, each ended by a zero, then a zero; then the number each descriptor takes in the child.
	std::vector<std::string> arguments;
	size_t at = 1;
	while (at < bytes.size() && bytes[at]) {
		const auto end = bytes.find('\0', at);
		if (end == bytes.npos)
			break;
		arguments.push_back(bytes.substr(at, end - at));
		at = end + 1;
	}
	++at;
	std::vector<int> targets;
	for (; at + 4 <= bytes.size(); at += 4) {
		int32_t target;
		std::memcpy(&target, bytes.data() + at, 4);
		targets.push_back(target);
	}
	char self[4096];
	const auto self_length = ::readlink("/proc/self/exe", self, sizeof(self) - 1);
	// Only the runtime itself, and only to run one of its trusted programs.
	if (arguments.size() < 2 || self_length <= 0 || arguments[0] != std::string(self, size_t(self_length)) || !trusted_image(arguments.back()) ||
		targets.size() != descriptors.size()) {
		send_message(socket, answer(-1, EACCES), {});
		return;
	}
	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	std::vector<int> moved;
	for (size_t index = 0; index < descriptors.size(); ++index) {
		const int copy = ::fcntl(descriptors[index], F_DUPFD_CLOEXEC, 1024);
		if (copy >= 0) {
			moved.push_back(copy);
			posix_spawn_file_actions_adddup2(&actions, copy, targets[index]);
		}
	}
	pid_t child = 0;
	const int status = spawn_outside(child, actions, arguments);
	posix_spawn_file_actions_destroy(&actions);
	for (const int descriptor : moved)
		::close(descriptor);
	if (status) {
		send_message(socket, answer(-1, status), {});
		return;
	}
	const int process = int(::syscall(SYS_pidfd_open, child, 0));
	send_message(socket, answer(child, 0), process >= 0 ? std::vector<int>{process} : std::vector<int>{});
	if (process >= 0)
		::close(process);
}

// Whether root alone can change what an absolute path leads to. Each folder is checked before the names in it, so no other user can swap a
// name that was checked.
bool only_root_writes(const std::filesystem::path &path)
{
	std::filesystem::path part = "/";
	for (const auto &name : path.relative_path()) {
		part /= name;
		struct stat status{};
		if (::lstat(part.c_str(), &status) || S_ISLNK(status.st_mode) || status.st_uid != 0 || status.st_mode & (S_IWGRP | S_IWOTH))
			return false;
	}
	return path.is_absolute();
}

// The helper that a bridge's manifest names in its line "helper = /path". Empty, and noted in sandbox.log, when root alone does not control
// both files.
std::string bridge_helper(const std::string &name)
{
	const auto manifest = "/usr/share/raven/bridges/" + name + ".conf";
	std::string helper;
	if (only_root_writes(manifest)) {
		constexpr std::string_view key = "helper = ";
		std::ifstream input(manifest);
		for (std::string line; std::getline(input, line);)
			if (line.starts_with(key))
				helper = line.substr(key.size());
		if (only_root_writes(helper) && !::access(helper.c_str(), X_OK))
			return helper;
	}
	sandbox().refuse(helper.empty() ? manifest : helper, "bridge");
	return {};
}

// Starts a program with a connection of this type as descriptor 3 and `errors` as its error output. The other end of the connection, or -1.
int start_helper(const std::vector<std::string> &arguments, int type, int errors)
{
	int pair[2];
	if (::socketpair(AF_UNIX, type | SOCK_CLOEXEC, 0, pair))
		return -1;
	::fcntl(pair[0], F_SETFL, O_NONBLOCK);
	// The helper's end moves above the numbers that the actions fill.
	const int end = ::fcntl(pair[1], F_DUPFD_CLOEXEC, 10);
	::close(pair[1]);
	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	if (errors >= 0)
		posix_spawn_file_actions_adddup2(&actions, errors, 2);
	posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDWR, 0);
	posix_spawn_file_actions_adddup2(&actions, 0, 1);
	posix_spawn_file_actions_adddup2(&actions, end, 3);
	posix_spawn_file_actions_addclosefrom_np(&actions, 4);
	// The broker's own folder can be one that the program writes to, and an empty entry of LD_LIBRARY_PATH means the current folder.
	posix_spawn_file_actions_addchdir_np(&actions, "/");
	pid_t child = 0;
	// In a session of its own, a Ctrl+C that the program handles does not end the helper.
	const bool started = end >= 0 && !spawn_outside(child, actions, arguments, POSIX_SPAWN_SETSID);
	posix_spawn_file_actions_destroy(&actions);
	::close(end);
	if (started)
		return pair[0];
	::close(pair[0]);
	return -1;
}

// The process that shows the program's icons near the clock (serve_tray), the runtime itself under another mode.
int start_tray()
{
	char self[4096];
	const auto length = ::readlink("/proc/self/exe", self, sizeof(self) - 1);
	return length <= 0 ? -1 : start_helper({std::string(self, size_t(length)), "--serve-tray"}, SOCK_SEQPACKET, -1);
}

void tray_for(int socket)
{
	const int connection = start_tray();
	send_message(socket, answer(connection < 0 ? -1 : 0, connection < 0 ? ENOENT : 0), connection < 0 ? std::vector<int>{} : std::vector<int>{connection});
	if (connection >= 0)
		::close(connection);
}

// Answers whether a bridge has a helper, and for an open also starts it.
void bridge_for(int socket, const std::string &bytes, const std::vector<int> &descriptors)
{
	const auto name = sandbox().bridge(from_utf8(bytes.substr(1)));
	const auto helper = name.empty() ? std::string() : bridge_helper(name);
	bool found = !helper.empty();
	int connection = -1;
	if (found && bytes[0] == request_bridge) {
		// The prefix is its argument.
		connection = start_helper({helper, broker_prefix.string()}, SOCK_STREAM, descriptors.empty() ? -1 : descriptors.front());
		found = connection >= 0;
		if (!found)
			sandbox().refuse(helper, "bridge");
	}
	send_message(socket, answer(found ? 0 : -1, found ? 0 : ENOENT), connection < 0 ? std::vector<int>{} : std::vector<int>{connection});
	if (connection >= 0)
		::close(connection);
}

[[noreturn]] void serve(int socket, bool linked);

// A channel to this broker for a runtime started inside the confinement: a process of its own, outside the confinement as the broker is,
// serves it.
void link_for(int socket)
{
	int pair[2];
	if (::socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair)) {
		send_message(socket, answer(-1, errno), {});
		return;
	}
	const pid_t server = ::fork();
	if (server == 0) {
		::close(pair[0]);
		::close(socket);
		// Outlives the parent launcher/broker so surviving children keep their outer broker until their own socket closes.
		serve(pair[1], true);
	}
	::close(pair[1]);
	send_message(socket, server < 0 ? answer(-1, EAGAIN) : answer(1, 0), server < 0 ? std::vector<int>{} : std::vector<int>{pair[0]});
	::close(pair[0]);
}

// `linked`: the channel of a runtime started inside the confinement, which only asks for what the host alone can do, and for channels
// of its own to hand on.
[[noreturn]] void serve(int socket, bool linked)
{
	for (;;) {
		pollfd entry{socket, POLLIN, 0};
		const int ready = ::poll(&entry, 1, 1000);
		// The trusted programs and the bridge helpers it started are its children: none is left a zombie.
		while (::waitpid(-1, nullptr, WNOHANG) > 0) {}
		if (ready <= 0)
			continue;
		std::string bytes;
		std::vector<int> descriptors;
		if (!receive_message(socket, bytes, descriptors))
			::_exit(0);
		if (bytes.size() >= 1 && bytes[0] == request_link) {
			for (const int descriptor : descriptors)
				::close(descriptor);
			descriptors.clear();
			link_for(socket);
		} else if (linked && bytes.size() >= 2 && bytes[0] == request_host_for) {
			// The program's name, the program that asked for it, then each target.
			auto parts = request_parts(bytes);
			if (parts.size() < 2)
				send_message(socket, answer(-1, EINVAL), {});
			else {
				const auto name = parts[0], caller = parts[1];
				parts.erase(parts.begin(), parts.begin() + 2);
				send_message(socket, answer(sandbox().launch_on_host(name, parts, from_utf8(caller), true) ? 1 : 0, 0), {});
			}
		} else if (linked && bytes.size() >= 2 && bytes[0] == request_mail_for) {
			// The address, the program that asked, then each file.
			auto parts = request_parts(bytes);
			if (parts.size() < 2)
				send_message(socket, answer(-1, EINVAL), {});
			else {
				const auto address = parts[0], caller = parts[1];
				parts.erase(parts.begin(), parts.begin() + 2);
				send_message(socket, answer(sandbox().compose_on_host(address, parts, from_utf8(caller), true) ? 1 : 0, 0), {});
			}
		} else if (bytes.size() >= 2 && (bytes[0] == request_bridge || bytes[0] == request_bridge_probe))
			bridge_for(socket, bytes, descriptors);
		else if (!bytes.empty() && bytes[0] == request_tray)
			tray_for(socket);
		else if (linked && (bytes.empty() || (bytes[0] != request_address && bytes[0] != request_notice)))
			send_message(socket, answer(-1, EACCES), {});
		else if (bytes.size() >= 9 && bytes[0] == request_open)
			open_for(socket, bytes);
		else if (bytes.size() >= 2 && bytes[0] == request_spawn)
			spawn_for(socket, bytes, descriptors);
		else if (bytes.size() >= 3 && bytes[0] == request_change)
			change_for(socket, bytes);
		else if (bytes.size() >= 2 && bytes[0] == request_host) {
			// The program's name, then each target, each ended by a zero.
			auto parts = request_parts(bytes);
			const auto name = parts.empty() ? std::string() : parts.front();
			if (!parts.empty())
				parts.erase(parts.begin());
			send_message(socket, answer(sandbox().open_on_host(name, parts) ? 1 : 0, 0), {});
		} else if (bytes.size() >= 2 && bytes[0] == request_mail) {
			// The address, then each file.
			auto parts = request_parts(bytes);
			const auto address = parts.empty() ? std::string() : parts.front();
			if (!parts.empty())
				parts.erase(parts.begin());
			send_message(socket, answer(sandbox().compose_mail(address, parts) ? 1 : 0, 0), {});
		} else if (bytes.size() >= 2 && bytes[0] == request_address)
			send_message(socket, answer(sandbox().open_address(bytes.substr(1)) ? 1 : 0, 0), {});
		else if (bytes.size() >= 2 && bytes[0] == request_notice) {
			// The program's name, the title, then the text.
			auto parts = request_parts(bytes);
			parts.resize(3);
			send_message(socket, answer(sandbox().notify(parts[0], parts[1], parts[2]) ? 1 : 0, 0), {});
		}
		else
			send_message(socket, answer(-1, EINVAL), {});
		for (const int descriptor : descriptors)
			::close(descriptor);
	}
}

void allow(int ruleset, const std::filesystem::path &path, uint64_t rights, uint64_t handled, int flags = 0)
{
	if (path.empty())
		return;
	const int folder = ::open(path.c_str(), O_PATH | O_CLOEXEC | flags);
	if (folder < 0)
		return;
	struct stat status{};
	if (::fstat(folder, &status) == 0 && !S_ISDIR(status.st_mode))
		rights &= file_rights;
	landlock_path_beneath_attr rule{};
	rule.allowed_access = rights & handled;
	rule.parent_fd = folder;
	::syscall(SYS_landlock_add_rule, ruleset, LANDLOCK_RULE_PATH_BENEATH, &rule, 0);
	::close(folder);
}

std::filesystem::path environment_path(const char *name)
{
	const char *value = std::getenv(name);
	return value && *value == '/' ? std::filesystem::path(value) : std::filesystem::path();
}

// Whether a link that the program puts in one of the `writable` folders could change where `path` leads: a folder on the way there, or on
// the way of a link met there, lies in one of them by its real path. More links than `links` count as such a way.
bool replaceable(const std::filesystem::path &path, const std::vector<std::filesystem::path> &writable, int links = 8)
{
	std::error_code error;
	for (auto folder = path; folder != folder.parent_path(); folder = folder.parent_path()) {
		const auto real = std::filesystem::weakly_canonical(folder, error);
		for (const auto &open : writable)
			if (const auto base = std::filesystem::weakly_canonical(open, error); !open.empty() && !base.empty() && within(real, base))
				return true;
		if (std::filesystem::is_symlink(std::filesystem::symlink_status(folder, error)) &&
			(!links || replaceable(folder.parent_path() / std::filesystem::read_symlink(folder, error), writable, links - 1)))
			return true;
	}
	return false;
}

// Leaves a forked process none of its parent's files but one. Each number stays taken, by /dev/null: the runtime remembers some of them, as
// the watch of the prefix's folders that a fork closes and makes again, and one closed here could come back as a channel it then closes.
void let_go(int kept)
{
	const int null = ::open("/dev/null", O_RDWR | O_CLOEXEC);
	DIR *const folder = null >= 0 ? ::opendir("/proc/self/fd") : nullptr;
	if (!folder)
		::_exit(0);
	std::vector<int> open;
	while (const dirent *entry = ::readdir(folder))
		if (const int number = std::atoi(entry->d_name); entry->d_name[0] != '.' && number != ::dirfd(folder) && number != null && number != kept)
			open.push_back(number);
	::closedir(folder);
	for (const int number : open)
		::dup3(null, number, number > 2 ? O_CLOEXEC : 0);
	::close(null);
}

// Waits for what the runtimes forked from the host ask, and forks each one's broker with its first request still unread. It ends with
// the last of them, once the host is gone.
[[noreturn]] void keep(int channel)
{
	std::vector<int> runtimes;
	for (;;) {
		std::vector<pollfd> waiting;
		if (channel >= 0)
			waiting.push_back({channel, POLLIN, 0});
		for (const int runtime : runtimes)
			waiting.push_back({runtime, POLLIN, 0});
		if (waiting.empty())
			::_exit(0);
		const int ready = ::poll(waiting.data(), waiting.size(), 1000);
		while (::waitpid(-1, nullptr, WNOHANG) > 0) {}
		if (ready <= 0)
			continue;
		for (const auto &entry : waiting) {
			if (!entry.revents)
				continue;
			if (entry.fd == channel) {
				std::string bytes;
				std::vector<int> handed;
				if (receive_message(channel, bytes, handed))
					runtimes.insert(runtimes.end(), handed.begin(), handed.end());
				else {
					::close(channel);
					channel = -1;
				}
				continue;
			}
			// A runtime that ended leaves nothing to read.
			char first;
			if (::recv(entry.fd, &first, 1, MSG_PEEK | MSG_DONTWAIT) > 0) {
				const pid_t broker = ::fork();
				if (broker < 0)
					continue;
				if (broker == 0) {
					let_go(entry.fd);
					serve(entry.fd, false);
				}
			}
			std::erase(runtimes, entry.fd);
			::close(entry.fd);
		}
	}
}

}

void keep_brokers(const std::filesystem::path &prefix)
{
	int pair[2];
	if (::socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair))
		return;
	const pid_t keeper = ::fork();
	if (keeper == 0) {
		// It holds nothing of the start the host was made for.
		const int channel = ::fcntl(pair[1], F_DUPFD_CLOEXEC, 3);
		let_go(channel);
		broker_prefix = prefix;
		keep(channel);
	}
	::close(pair[1]);
	if (keeper < 0)
		::close(pair[0]);
	else
		keeper_socket = pair[0];
}

bool trusted_image(const std::filesystem::path &image)
{
	std::error_code error;
	const auto runtime = std::filesystem::read_symlink("/proc/self/exe", error).parent_path();
	const auto file = std::filesystem::canonical(image, error);
	if (error)
		return false;
	const auto name = file.filename().string();
	return (file.parent_path() == runtime || file.parent_path() == runtime / "x86") && (name == "control.exe" || name == "raven-picker.exe");
}

bool confined()
{
	return is_confined;
}

bool confine(const std::filesystem::path &prefix, bool abstract_sockets)
{
	if (const char *off = std::getenv("RAVEN_NO_CONFINE"); off && *off == '1')
		return false;
	const long abi = ::syscall(SYS_landlock_create_ruleset, nullptr, 0, LANDLOCK_CREATE_RULESET_VERSION);
	if (abi < 1)
		return false;
	RulesetAttributes attributes;
	attributes.handled_access_fs = (1ull << 13) - 1;
	if (abi >= 2)
		attributes.handled_access_fs |= fs_refer;
	if (abi >= 3)
		attributes.handled_access_fs |= fs_truncate;
	if (abi >= 5)
		attributes.handled_access_fs |= fs_ioctl_dev;
	// A confined program cannot signal a process outside, not the host's and not another program's runtime, nor reach a host service
	// listening on an abstract socket name; the runtime's own pipes are socket files.
	if (abi >= 6)
		attributes.scoped = scope_signal | (abstract_sockets ? 0 : scope_abstract_unix_socket);
	const size_t size = abi >= 6 ? sizeof(RulesetAttributes) : abi >= 4 ? 16 : 8;
	const int ruleset = int(::syscall(SYS_landlock_create_ruleset, &attributes, size, 0));
	if (ruleset < 0)
		return false;
	const uint64_t all = attributes.handled_access_fs;
	std::error_code error;
	const auto runtime = std::filesystem::read_symlink("/proc/self/exe", error).parent_path();
	// The system: its programs, libraries, settings and devices, and the runtime's own files.
	for (const char *system : {"/usr", "/bin", "/sbin", "/lib", "/lib32", "/lib64", "/libx32", "/etc", "/opt", "/nix", "/gnu"})
		allow(ruleset, system, run_rights, all);
	allow(ruleset, runtime, run_rights, all);
	allow(ruleset, environment_path("RAVEN_OPENGL_DIRECTORY"), run_rights, all);
#ifdef RAVEN_FONT_DIRECTORY
	// The fonts the runtime draws text with, when they are not bundled beside it: the README's build keeps them in components/text.
	allow(ruleset, RAVEN_FONT_DIRECTORY, read_rights, all);
#endif
	// The Direct3D libraries come from each folder RAVEN_D3D_DIRECTORY lists, separated by colons.
	if (const char *directories = std::getenv("RAVEN_D3D_DIRECTORY"))
		for (std::string_view rest = directories; !rest.empty();) {
			const auto colon = rest.find(':');
			if (const auto part = rest.substr(0, colon); !part.empty())
				allow(ruleset, std::filesystem::path(std::string(part)), run_rights, all);
			rest = colon == rest.npos ? std::string_view() : rest.substr(colon + 1);
		}
	allow(ruleset, "/run", read_rights, all);
	allow(ruleset, "/var/cache", read_rights, all);
	allow(ruleset, "/sys", read_rights, all);
	allow(ruleset, "/proc", read_rights | LANDLOCK_ACCESS_FS_WRITE_FILE, all);
	allow(ruleset, "/dev", all, all);
	// The places the runtime and the libraries it uses keep their work: the prefix, the session's runtime folder, temporary files.
	allow(ruleset, prefix, all, all);
	// The installed programs' layers beside it, which each program writes its own changes to, and the records of what each one owns,
	// which only an installation outside the confinement writes.
	std::filesystem::create_directories(layers_directory(prefix), error);
	allow(ruleset, layers_directory(prefix), all, all);
	allow(ruleset, apps_directory(prefix), read_rights, all);
	for (const char *work : {"XDG_RUNTIME_DIR", "TMPDIR"})
		allow(ruleset, environment_path(work), all, all);
	allow(ruleset, "/tmp", all, all);
	// From the person's home, only what drawing and sound need: font and shader caches, fonts, cursors, the sound server's cookie.
	const auto home = environment_path("HOME");
	// The cache folder is XDG_CACHE_HOME, which needs no HOME, or else ~/.cache.
	auto cache = environment_path("XDG_CACHE_HOME");
	if (cache.empty() && !home.empty())
		cache = home / ".cache";
	// A folder the program writes could hold a link that an earlier run put on the way to the cache folder, so then the cache folders get
	// no rules of their own and are not made here: by their real paths they lie in that folder, or wherever the link points.
	std::vector<std::filesystem::path> writable{prefix, layers_directory(prefix), environment_path("XDG_RUNTIME_DIR"), environment_path("TMPDIR"),
		"/tmp", "/dev"};
	for (const auto &grant : sandbox().grants())
		if (grant.write)
			writable.push_back(grant.host);
	// raven-roots holds the code signing roots the runtime downloads from Microsoft the first time it checks a signature.
	// raven-nvidia holds NVIDIA's shader cache and raven-opencl the kernels the OpenCL drivers compiled: those the host's programs share
	// stay closed to the program.
	// A link at one of these names gets no rule: a program that can write the cache folder could point it at any folder.
	if (!cache.empty() && !replaceable(cache, writable))
		for (const char *kept : {"mesa_shader_cache", "mesa_shader_cache_db", "mesa_shader_cache_sf", "fontconfig", "raven-roots", "raven-nvidia", "raven-opencl"}) {
			std::filesystem::create_directories(cache / kept, error);
			allow(ruleset, cache / kept, all, all, O_NOFOLLOW | O_DIRECTORY);
		}
	if (!home.empty())
		for (const char *read : {".local/share/fonts", ".fonts", ".config/fontconfig", ".config/pulse", ".icons", ".local/share/icons", ".Xauthority"})
			allow(ruleset, home / read, read_rights, all);
	allow(ruleset, environment_path("XAUTHORITY"), read_rights, all);
	allow(ruleset, environment_path("RAVEN_GAMEPAD_RECORDING"), read_rights, all);
	// The host paths the program was granted when it started.
	for (const auto &grant : sandbox().grants())
		allow(ruleset, grant.host, grant.write ? all : read_rights, all);

	// The broker starts before the confinement and stays outside it.
	broker_prefix = prefix;
	int pair[2];
	if (::socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair)) {
		::close(ruleset);
		return false;
	}
	const bool kept = keeper_socket >= 0 && send_message(keeper_socket, "r", {pair[1]});
	if (keeper_socket >= 0)
		::close(std::exchange(keeper_socket, -1));
	const pid_t broker = kept ? 0 : ::fork();
	if (!kept && broker == 0) {
		::close(pair[0]);
		::close(ruleset);
		::prctl(PR_SET_PDEATHSIG, SIGKILL);
		serve(pair[1], false);
	}
	::close(pair[1]);
	if (broker < 0) {
		::close(pair[0]);
		::close(ruleset);
		return false;
	}
	broker_socket = pair[0];
	// Set here, after the broker is forked: the host programs the broker starts keep the host's own cache.
	if (!cache.empty()) {
		::setenv("__GL_SHADER_DISK_CACHE_PATH", (cache / "raven-nvidia").c_str(), 1);
		for (const char *driver : {"POCL_CACHE_DIR", "NEO_CACHE_DIR"})
			::setenv(driver, (cache / "raven-opencl").c_str(), 1);
	}
	if (::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || ::syscall(SYS_landlock_restrict_self, ruleset, 0)) {
		::close(ruleset);
		return false;
	}
	::close(ruleset);
	is_confined = true;
	// The kernel confines the calling thread and what it starts from now on: a thread already running stays outside.
	if (std::getenv("RAVEN_TRACE_CONFINE")) {
		size_t threads = 0;
		for (const auto &entry : std::filesystem::directory_iterator("/proc/self/task", error))
			threads += entry.is_directory(error) ? 1 : 0;
		std::fprintf(stderr, "raven: confined, %zu thread(s) running\n", threads);
	}
	return true;
}

namespace {

// A change the confinement refused, asked of the broker; the host call's result and errno.
int brokered_change(char operation, const std::filesystem::path &first, const std::filesystem::path &second = {})
{
	std::string request{request_change, operation};
	request += first.string();
	request += '\0';
	if (!second.empty()) {
		request += second.string();
		request += '\0';
	}
	std::vector<int> returned;
	const auto result = ask(request, {}, returned);
	for (const int descriptor : returned)
		::close(descriptor);
	return result < 0 ? -1 : 0;
}

bool refused_by_confinement(int result)
{
	return result != 0 && (errno == EACCES || errno == EPERM || errno == EXDEV) && confined();
}

}

int host_mkdir(const std::filesystem::path &host)
{
	const int result = ::mkdir(host.c_str(), 0777);
	return refused_by_confinement(result) ? brokered_change('d', std::filesystem::absolute(host)) : result;
}

int host_remove(const std::filesystem::path &host, bool directory)
{
	const int result = directory ? ::rmdir(host.c_str()) : ::unlink(host.c_str());
	return refused_by_confinement(result) ? brokered_change(directory ? 'r' : 'u', std::filesystem::absolute(host)) : result;
}

int host_rename(const std::filesystem::path &from, const std::filesystem::path &to)
{
	const int result = ::rename(from.c_str(), to.c_str());
	return refused_by_confinement(result) ? brokered_change('m', std::filesystem::absolute(from), std::filesystem::absolute(to)) : result;
}

int brokered_open(const std::filesystem::path &host, int flags, mode_t mode)
{
	std::string request(9, '\0');
	request[0] = request_open;
	const int32_t sent_flags = flags;
	const uint32_t sent_mode = mode;
	std::memcpy(request.data() + 1, &sent_flags, 4);
	std::memcpy(request.data() + 5, &sent_mode, 4);
	request += host.string();
	std::vector<int> returned;
	const auto result = ask(request, {}, returned);
	if (result < 0 || returned.empty()) {
		for (const int descriptor : returned)
			::close(descriptor);
		if (result >= 0)
			errno = EACCES;
		return -1;
	}
	for (size_t index = 1; index < returned.size(); ++index)
		::close(returned[index]);
	return returned[0];
}

std::pair<pid_t, int> brokered_spawn(const std::vector<std::string> &arguments, const std::vector<std::pair<int, int>> &descriptors)
{
	std::string request(1, request_spawn);
	for (const auto &argument : arguments) {
		request += argument;
		request += '\0';
	}
	request += '\0';
	std::vector<int> sources;
	for (const auto &[source, target] : descriptors) {
		const int32_t number = target;
		request.append(reinterpret_cast<const char *>(&number), 4);
		sources.push_back(source);
	}
	std::vector<int> returned;
	const auto pid = ask(request, sources, returned);
	if (pid <= 0) {
		for (const int descriptor : returned)
			::close(descriptor);
		return {-1, -1};
	}
	return {pid_t(pid), returned.empty() ? -1 : returned[0]};
}

// A request whose parts are each ended by a zero but the last.
static std::string joined_request(char kind, std::string_view first, const std::vector<std::string> &rest)
{
	std::string request(1, kind);
	request += first;
	for (const auto &part : rest) {
		request += '\0';
		request += part;
	}
	return request;
}

static bool granted(const std::string &request)
{
	std::vector<int> returned;
	const bool done = ask(request, {}, returned) == 1;
	for (const int descriptor : returned)
		::close(descriptor);
	return done;
}

bool brokered_host(std::string_view name, const std::vector<std::string> &targets)
{
	return granted(joined_request(request_host, name, targets));
}

bool brokered_mail(std::string_view address, const std::vector<std::string> &files)
{
	return granted(joined_request(request_mail, address, files));
}

bool brokered_address(std::string_view address)
{
	return granted(std::string(1, request_address) + std::string(address));
}

static std::string notice_request(std::string_view application, std::string_view title, std::string_view text)
{
	std::string request(1, request_notice);
	request += application;
	request += '\0';
	request += title;
	request += '\0';
	request += text;
	return request;
}

bool brokered_notice(std::string_view application, std::string_view title, std::string_view text)
{
	return granted(notice_request(application, title, text));
}

int host_broker_channel()
{
	std::vector<int> returned;
	int64_t linked = -1;
	const std::string request(1, request_link);
	if (outer_socket >= 0)
		linked = ask_on(outer_socket, outer_lock(), request, {}, returned);
	else if (is_confined)
		linked = ask(request, {}, returned);
	else
		return -1;
	if (linked != 1 || returned.size() != 1) {
		for (const int descriptor : returned)
			::close(descriptor);
		return -1;
	}
	return returned[0];
}

void adopt_host_broker(int descriptor)
{
	if (descriptor < 0 || ::fcntl(descriptor, F_SETFD, FD_CLOEXEC))
		return;
	outer_socket = descriptor;
}

bool host_brokered()
{
	return outer_socket >= 0;
}

static bool granted_outside(const std::string &request)
{
	std::vector<int> returned;
	const bool done = ask_on(outer_socket, outer_lock(), request, {}, returned) == 1;
	for (const int descriptor : returned)
		::close(descriptor);
	return done;
}

bool forwarded_host(std::string_view name, const std::vector<std::string> &targets, std::string_view caller)
{
	auto parts = targets;
	parts.emplace(parts.begin(), caller);
	return granted_outside(joined_request(request_host_for, name, parts));
}

bool forwarded_mail(std::string_view address, const std::vector<std::string> &files, std::string_view caller)
{
	auto parts = files;
	parts.emplace(parts.begin(), caller);
	return granted_outside(joined_request(request_mail_for, address, parts));
}

bool forwarded_address(std::string_view address)
{
	return granted_outside(std::string(1, request_address) + std::string(address));
}

bool forwarded_notice(std::string_view application, std::string_view title, std::string_view text)
{
	return granted_outside(notice_request(application, title, text));
}

int brokered_bridge(std::string_view name, bool open)
{
	if (!host_brokered() && !confined()) {
		errno = EACCES;
		return -1;
	}
	const auto request = std::string(1, open ? request_bridge : request_bridge_probe) + std::string(name);
	const auto errors = ::fcntl(2, F_GETFD) < 0 ? std::vector<int>{} : std::vector<int>{2};
	std::vector<int> returned;
	const auto result = host_brokered() ? ask_on(outer_socket, outer_lock(), request, errors, returned) : ask(request, errors, returned);
	return result < 0 || !open ? int(result) : returned.empty() ? -1 : returned.front();
}

int open_tray()
{
	if (!host_brokered() && !confined())
		return start_tray();
	const std::string request(1, request_tray);
	std::vector<int> returned;
	const auto result = host_brokered() ? ask_on(outer_socket, outer_lock(), request, {}, returned) : ask(request, {}, returned);
	return result < 0 || returned.empty() ? -1 : returned.front();
}

}
