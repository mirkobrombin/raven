#include "confine.h"
#include "apps.h"
#include "bridge.h"
#include "sandbox.h"
#include "text.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <linux/landlock.h>
#include <mutex>
#include <new>
#include <poll.h>
#include <set>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

namespace raven {

namespace {

int broker_socket = -1;
// The channel to the broker of the outermost confined runtime, handed by the runtime that started this one (see host_broker_channel).
int outer_socket = -1;
bool is_confined = false;
// The prefix a broker serves, as confine() was given it.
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
	request_host_for = 'f', request_notice = 'n', request_bridges = 'B', request_bridge_probe = 'p', request_bridge_open = 'b' };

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
	descriptors.clear();
	if (received <= 0)
		return false;
	bytes.resize(size_t(received));
	for (auto *header = CMSG_FIRSTHDR(&message); header; header = CMSG_NXTHDR(&message, header))
		if (header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_RIGHTS) {
			const size_t count = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int);
			const auto *first = reinterpret_cast<const int *>(CMSG_DATA(header));
			descriptors.insert(descriptors.end(), first, first + count);
		}
	// A message cut short, of its bytes or of its descriptors, is refused whole, with every descriptor that did come.
	if (message.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) {
		for (const int descriptor : descriptors)
			::close(descriptor);
		descriptors.clear();
		errno = EMSGSIZE;
		return false;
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

// Asks a broker and waits for its answer, with the descriptors it sends back and, in `rest`, what follows the answer.
int64_t ask_on(int socket, std::mutex &lock, const std::string &request, const std::vector<int> &descriptors, std::vector<int> &returned,
	std::string *rest = nullptr)
{
	std::lock_guard guard(lock);
	std::string bytes;
	if (socket < 0 || !send_message(socket, request, descriptors) || !receive_message(socket, bytes, returned) || bytes.size() < 12) {
		for (const int descriptor : returned)
			::close(descriptor);
		returned.clear();
		errno = EACCES;
		return -1;
	}
	int64_t value;
	int error;
	std::memcpy(&value, bytes.data(), 8);
	std::memcpy(&error, bytes.data() + 8, 4);
	if (rest)
		*rest = bytes.substr(12);
	errno = error;
	return value;
}

int64_t ask(const std::string &request, const std::vector<int> &descriptors, std::vector<int> &returned, std::string *rest = nullptr)
{
	return ask_on(broker_socket, broker_lock(), request, descriptors, returned, rest);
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
	posix_spawnattr_t attributes;
	posix_spawnattr_init(&attributes);
	sigset_t none, all;
	sigemptyset(&none);
	sigfillset(&all);
	posix_spawnattr_setsigmask(&attributes, &none);
	posix_spawnattr_setsigdefault(&attributes, &all);
	posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
	std::vector<char *> argv;
	for (auto &argument : arguments)
		argv.push_back(argument.data());
	argv.push_back(nullptr);
	pid_t child = 0;
	const int status = ::posix_spawn(&child, argv[0], &actions, &attributes, argv.data(), environ);
	posix_spawnattr_destroy(&attributes);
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

// The host bridges of a launch (bridge.h), in its brokers: the outer broker reads the policy once, when the runtime starts its program,
// and each linked broker forked after that shares it.
struct Bridges {
	bool active = false;
	BridgePolicy policy;
	std::string session;
	// The helpers this broker started that still run.
	std::set<pid_t> helpers;
	// The limits count every helper of the launch: the brokers share this page, as each linked one is forked from the outer one.
	struct Shared {
		std::atomic<int> live{0}, started{0};
		std::atomic<int64_t> second{0};
	} *shared = nullptr;
} bridges;
static_assert(std::atomic<int>::is_always_lock_free && std::atomic<int64_t>::is_always_lock_free, "the brokers share these counts");
constexpr int helpers_at_once = 32, helpers_per_second = 64;

// The answer that lists the reserved pipe names, each ended by a zero.
void send_bridges(int socket)
{
	std::string names;
	for (const auto &name : bridges.policy.reserved)
		names += name + '\0';
	send_message(socket, answer(int64_t(bridges.policy.reserved.size()), 0) + names, {});
}

// The runtime's request when it starts its program: the policy of this launch, read once.
void start_bridges_for(int socket)
{
	if (!bridges.active) {
		void *page = ::mmap(nullptr, sizeof(Bridges::Shared), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
		unsigned long long random[2];
		if (page == MAP_FAILED || ::getrandom(random, sizeof(random), 0) != ssize_t(sizeof(random))) {
			send_message(socket, answer(-1, EAGAIN), {});
			return;
		}
		bridges.shared = new (page) Bridges::Shared;
		char session[33];
		std::snprintf(session, sizeof(session), "%016llx%016llx", random[0], random[1]);
		bridges.session = session;
		bridges.policy = read_bridge_policy(broker_prefix, true);
		bridges.active = true;
	}
	send_bridges(socket);
}

// Whether a helper may start now, and with `take` counts it as started: at most helpers_at_once run, and helpers_per_second start in a
// second, in the whole launch.
bool room_for_helper(bool take)
{
	auto &shared = *bridges.shared;
	timespec now{};
	::clock_gettime(CLOCK_MONOTONIC, &now);
	if (int64_t second = shared.second; second != now.tv_sec && shared.second.compare_exchange_strong(second, now.tv_sec))
		shared.started = 0;
	if (!take)
		return shared.live < helpers_at_once && shared.started < helpers_per_second;
	if (shared.live.fetch_add(1) < helpers_at_once && shared.started.fetch_add(1) < helpers_per_second)
		return true;
	--shared.live;
	return false;
}

// A bridge's name, or none for the list of reserved names: whether a helper would take an open now (probe), or a connection to a new
// helper (open). No descriptor comes with the request, and the answer to an open carries exactly one, the connected end of a socket pair
// that does not block; a failure carries none and its errno: EACCES before the launch's policy was read, ENOENT for a name without a
// route, EBUSY while the launch runs as many helpers as it may.
void bridge_for(int socket, const std::string &bytes, const std::vector<int> &descriptors)
{
	const auto name = bytes.substr(1);
	if (!descriptors.empty() || (name.empty() ? bytes[0] != request_bridge_probe : !bridge_token(name))) {
		send_message(socket, answer(-1, EINVAL), {});
		return;
	}
	if (!bridges.active) {
		send_message(socket, answer(-1, EACCES), {});
		return;
	}
	if (name.empty()) {
		send_bridges(socket);
		return;
	}
	const auto route = bridges.policy.routes.find(name);
	if (route == bridges.policy.routes.end() || !room_for_helper(bytes[0] == request_bridge_open)) {
		send_message(socket, answer(-1, route == bridges.policy.routes.end() ? ENOENT : EBUSY), {});
		return;
	}
	if (bytes[0] == request_bridge_probe) {
		send_message(socket, answer(0, 0), {});
		return;
	}
	int pair[2];
	pid_t helper = -1;
	if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0) {
		if (::fcntl(pair[0], F_SETFL, O_NONBLOCK) == 0)
			helper = start_bridge_helper(route->second, pair[1], broker_prefix, bridges.session);
		::close(pair[1]);
		if (helper < 0)
			::close(pair[0]);
	}
	if (helper < 0) {
		--bridges.shared->live;
		send_message(socket, answer(-1, EAGAIN), {});
		return;
	}
	// The helper is not waited for: its start, and whatever it starts in turn, happen while the broker serves other requests.
	bridges.helpers.insert(helper);
	send_message(socket, answer(0, 0), {pair[0]});
	::close(pair[0]);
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
		// The helpers of the parent broker are not children of this one, which neither reaps nor counts them.
		bridges.helpers.clear();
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
		for (pid_t ended; (ended = ::waitpid(-1, nullptr, WNOHANG)) > 0;)
			if (bridges.helpers.erase(ended))
				--bridges.shared->live;
		if (ready <= 0)
			continue;
		std::string bytes;
		std::vector<int> descriptors;
		if (!receive_message(socket, bytes, descriptors)) {
			if (errno == EMSGSIZE) {
				send_message(socket, answer(-1, EMSGSIZE), {});
				continue;
			}
			// The helpers still running finish their sessions; the launch's limits no longer count them.
			if (bridges.shared)
				bridges.shared->live -= int(bridges.helpers.size());
			::_exit(0);
		}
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
		} else if (!bytes.empty() && (bytes[0] == request_bridge_probe || bytes[0] == request_bridge_open))
			bridge_for(socket, bytes, descriptors);
		else if (linked && (bytes.empty() || (bytes[0] != request_address && bytes[0] != request_notice)))
			send_message(socket, answer(-1, EACCES), {});
		else if (bytes.size() == 1 && bytes[0] == request_bridges && descriptors.empty())
			start_bridges_for(socket);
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
	// raven-nvidia holds NVIDIA's shader cache: the one the host's programs share stays closed to the program.
	// A link at one of these names gets no rule: a program that can write the cache folder could point it at any folder.
	if (!cache.empty() && !replaceable(cache, writable))
		for (const char *kept : {"mesa_shader_cache", "mesa_shader_cache_db", "mesa_shader_cache_sf", "fontconfig", "raven-roots", "raven-nvidia"}) {
			std::filesystem::create_directories(cache / kept, error);
			allow(ruleset, cache / kept, all, all, O_NOFOLLOW | O_DIRECTORY);
		}
	if (!home.empty())
		for (const char *read : {".local/share/fonts", ".fonts", ".config/fontconfig", ".config/pulse", ".icons", ".local/share/icons", ".Xauthority"})
			allow(ruleset, home / read, read_rights, all);
	allow(ruleset, environment_path("XAUTHORITY"), read_rights, all);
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
	const pid_t broker = ::fork();
	if (broker == 0) {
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
	if (!cache.empty())
		::setenv("__GL_SHADER_DISK_CACHE_PATH", (cache / "raven-nvidia").c_str(), 1);
	if (::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || ::syscall(SYS_landlock_restrict_self, ruleset, 0)) {
		::close(ruleset);
		// An unconfined runtime keeps no broker: its end of the channel closing ends the broker.
		::close(broker_socket);
		broker_socket = -1;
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

bool brokered_host(std::string_view name, const std::vector<std::string> &targets)
{
	std::string request(1, request_host);
	request += name;
	for (const auto &target : targets) {
		request += '\0';
		request += target;
	}
	std::vector<int> returned;
	const bool opened = ask(request, {}, returned) == 1;
	for (const int descriptor : returned)
		::close(descriptor);
	return opened;
}

bool brokered_address(std::string_view address)
{
	std::vector<int> returned;
	const bool opened = ask(std::string(1, request_address) + std::string(address), {}, returned) == 1;
	for (const int descriptor : returned)
		::close(descriptor);
	return opened;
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
	std::vector<int> returned;
	const bool shown = ask(notice_request(application, title, text), {}, returned) == 1;
	for (const int descriptor : returned)
		::close(descriptor);
	return shown;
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

bool forwarded_host(std::string_view name, const std::vector<std::string> &targets, std::string_view caller)
{
	std::string request(1, request_host_for);
	request += name;
	request += '\0';
	request += caller;
	for (const auto &target : targets) {
		request += '\0';
		request += target;
	}
	std::vector<int> returned;
	const bool opened = ask_on(outer_socket, outer_lock(), request, {}, returned) == 1;
	for (const int descriptor : returned)
		::close(descriptor);
	return opened;
}

bool forwarded_address(std::string_view address)
{
	std::vector<int> returned;
	const bool opened = ask_on(outer_socket, outer_lock(), std::string(1, request_address) + std::string(address), {}, returned) == 1;
	for (const int descriptor : returned)
		::close(descriptor);
	return opened;
}

bool forwarded_notice(std::string_view application, std::string_view title, std::string_view text)
{
	std::vector<int> returned;
	const bool shown = ask_on(outer_socket, outer_lock(), notice_request(application, title, text), {}, returned) == 1;
	for (const int descriptor : returned)
		::close(descriptor);
	return shown;
}

namespace {

// The pipe names this launch reserves for bridges, set once before the program runs, and the broker that opens them.
std::vector<std::string> reserved_bridges;
enum class BridgeBroker { none, own, outer } bridge_broker = BridgeBroker::none;

// The name as bridges are declared: lowercase ASCII, which is the only case a bridge's name can match in; empty for any other name.
std::string bridge_name(std::u16string_view name)
{
	std::string folded;
	for (const char16_t character : name) {
		if (character > 0x7f)
			return {};
		folded += char(character >= 'A' && character <= 'Z' ? character + 32 : character);
	}
	return folded;
}

int64_t ask_bridge(char kind, std::u16string_view name, std::vector<int> &returned)
{
	const std::string request = kind + bridge_name(name);
	if (bridge_broker == BridgeBroker::own)
		return ask(request, {}, returned);
	if (bridge_broker == BridgeBroker::outer)
		return ask_on(outer_socket, outer_lock(), request, {}, returned);
	errno = EACCES;
	return -1;
}

}

void start_bridges(const std::filesystem::path &prefix)
{
	// The list of the broker outside every confinement, as host_broker_channel picks it: the policy it read for this launch. An unconfined
	// runtime reads only the names, and opens none.
	std::vector<int> returned;
	std::string names;
	int64_t count = -1;
	if (outer_socket >= 0)
		count = ask_on(outer_socket, outer_lock(), std::string(1, request_bridge_probe), {}, returned, &names);
	else if (is_confined)
		count = ask(std::string(1, request_bridges), {}, returned, &names);
	for (const int descriptor : returned)
		::close(descriptor);
	std::vector<std::string> listed;
	for (size_t at = 0, end; count >= 0 && (end = names.find('\0', at)) != names.npos; at = end + 1)
		listed.push_back(names.substr(at, end - at));
	if (count >= 0 && int64_t(listed.size()) == count && std::all_of(listed.begin(), listed.end(), bridge_token)) {
		reserved_bridges = std::move(listed);
		bridge_broker = outer_socket >= 0 ? BridgeBroker::outer : BridgeBroker::own;
	} else {
		reserved_bridges = read_bridge_policy(prefix, false).reserved;
		bridge_broker = BridgeBroker::none;
	}
	std::sort(reserved_bridges.begin(), reserved_bridges.end());
}

bool bridge_reserved(std::u16string_view name)
{
	return std::binary_search(reserved_bridges.begin(), reserved_bridges.end(), bridge_name(name));
}

int bridge_probe(std::u16string_view name)
{
	std::vector<int> returned;
	const auto result = ask_bridge(request_bridge_probe, name, returned);
	for (const int descriptor : returned)
		::close(descriptor);
	return result == 0 ? 0 : errno;
}

int bridge_open(std::u16string_view name)
{
	std::vector<int> returned;
	const auto result = ask_bridge(request_bridge_open, name, returned);
	const int error = errno;
	struct stat status{};
	if (result == 0 && returned.size() == 1 && ::fstat(returned[0], &status) == 0 && S_ISSOCK(status.st_mode) &&
		::fcntl(returned[0], F_SETFL, O_NONBLOCK) == 0)
		return returned[0];
	for (const int descriptor : returned)
		::close(descriptor);
	errno = result == 0 ? EPROTO : error;
	return -1;
}

}
