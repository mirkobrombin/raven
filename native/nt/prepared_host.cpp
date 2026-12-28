#include "prepared_host.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <map>
#include <mutex>
#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

namespace raven {

namespace {

// The number the host finds its channel at, and the ones a start's descriptors may go to besides 0 to 2: the host keeps them free of its own.
constexpr int host_channel = 3, first_target = 20, target_count = 64;
// The room of the host's own command line, which a start writes its arguments over: that is where other processes read what it runs.
constexpr size_t command_room = 16384;
constexpr size_t most_descriptors = 3 + 3 + target_count;

// What a request says in its file, before the number of each descriptor, the arguments and the environment.
struct Header {
	int32_t session, group;
	uint32_t descriptors, arguments, environment;
};

std::mutex channel_mutex;
int channel = -1;
bool allowed = false, tried = false;

// Sends one small message with descriptors, or receives one; the descriptors received close with an exec.
bool send_with(int socket, const void *data, size_t size, const std::vector<int> &descriptors)
{
	alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * most_descriptors)]{};
	iovec part{const_cast<void *>(data), size};
	msghdr message{};
	message.msg_iov = &part;
	message.msg_iovlen = 1;
	message.msg_control = control;
	message.msg_controllen = CMSG_SPACE(sizeof(int) * descriptors.size());
	cmsghdr *header = CMSG_FIRSTHDR(&message);
	header->cmsg_level = SOL_SOCKET;
	header->cmsg_type = SCM_RIGHTS;
	header->cmsg_len = CMSG_LEN(sizeof(int) * descriptors.size());
	std::memcpy(CMSG_DATA(header), descriptors.data(), sizeof(int) * descriptors.size());
	ssize_t sent;
	do
		sent = ::sendmsg(socket, &message, MSG_NOSIGNAL);
	while (sent < 0 && errno == EINTR);
	return sent == ssize_t(size);
}

ssize_t receive_with(int socket, void *data, size_t size, std::vector<int> &descriptors)
{
	alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * most_descriptors)]{};
	iovec part{data, size};
	msghdr message{};
	message.msg_iov = &part;
	message.msg_iovlen = 1;
	message.msg_control = control;
	message.msg_controllen = sizeof control;
	ssize_t got;
	do
		got = ::recvmsg(socket, &message, MSG_CMSG_CLOEXEC);
	while (got < 0 && errno == EINTR);
	if (const cmsghdr *header = got < 0 ? nullptr : CMSG_FIRSTHDR(&message); header && header->cmsg_type == SCM_RIGHTS) {
		descriptors.resize((header->cmsg_len - CMSG_LEN(0)) / sizeof(int));
		std::memcpy(descriptors.data(), CMSG_DATA(header), sizeof(int) * descriptors.size());
	}
	return got;
}

void close_all(const std::vector<int> &descriptors)
{
	for (const int descriptor : descriptors)
		if (descriptor >= 0)
			::close(descriptor);
}

int idle_milliseconds()
{
	const char *seconds = std::getenv("RAVEN_WARM_SECONDS");
	return std::max(seconds ? std::atoi(seconds) : 10, 1) * 1000;
}

bool wanted()
{
	const char *warm = std::getenv("RAVEN_WARM");
	cpu_set_t usable;
	return !(warm && std::strcmp(warm, "0") == 0) && !std::getenv("RAVEN_TRACE_FILE") && !std::getenv("RAVEN_BACKTRACE") &&
		(::sched_getaffinity(0, sizeof usable, &usable) != 0 || CPU_COUNT(&usable) > 1);
}

}

void allow_prepared_host()
{
	allowed = true;
}

int prepared_host_channel()
{
	std::lock_guard lock(channel_mutex);
	return channel < 0 ? -1 : ::fcntl(channel, F_DUPFD_CLOEXEC, 0);
}

void adopt_prepared_host(int descriptor)
{
	::fcntl(descriptor, F_SETFD, FD_CLOEXEC);
	std::lock_guard lock(channel_mutex);
	channel = descriptor;
}

bool keep_prepared_host(bool wide)
{
	std::lock_guard lock(channel_mutex);
	// The host the tree had ended, after a while without starts: another takes its place.
	if (pollfd host{channel, 0, 0}; channel >= 0 && ::poll(&host, 1, 0) > 0) {
		::close(std::exchange(channel, -1));
		tried = false;
	}
	if (!allowed || channel >= 0 || std::exchange(tried, true) || !wanted())
		return false;
	int pair[2];
	if (::socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair) != 0)
		return false;
	std::string self(4096, '\0'), mode(prepared_host_mode), width = wide ? "64" : "32", room(command_room, ' ');
	self.resize(size_t(std::max<ssize_t>(::readlink("/proc/self/exe", self.data(), self.size()), 0)));
	char *arguments[] = {self.data(), mode.data(), width.data(), room.data(), nullptr};
	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, pair[1], host_channel);
	posix_spawnattr_t attributes;
	posix_spawnattr_init(&attributes);
	sigset_t none, all;
	sigemptyset(&none);
	sigfillset(&all);
	posix_spawnattr_setsigmask(&attributes, &none);
	posix_spawnattr_setsigdefault(&attributes, &all);
	posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
	pid_t host = -1;
	const int failed = self.empty() ? ENOENT : ::posix_spawn(&host, self.c_str(), &actions, &attributes, arguments, environ);
	posix_spawnattr_destroy(&attributes);
	posix_spawn_file_actions_destroy(&actions);
	::close(pair[1]);
	if (failed) {
		::close(pair[0]);
		return false;
	}
	channel = pair[0];
	return true;
}

std::optional<PreparedStart> start_on_prepared_host(const std::vector<std::string> &arguments, const std::vector<std::pair<int, int>> &descriptors)
{
	std::lock_guard lock(channel_mutex);
	if (channel < 0 || descriptors.size() > 3 + target_count)
		return std::nullopt;
	Header header{::getsid(0), ::getpgrp(), uint32_t(descriptors.size()), uint32_t(arguments.size()), 0};
	std::string numbers, text;
	std::vector<int> passed{-1, -1, -1};
	for (const auto &[source, target] : descriptors) {
		if (target > 2 && (target < first_target || target >= first_target + target_count))
			return std::nullopt;
		numbers.append(reinterpret_cast<const char *>(&target), sizeof target);
		passed.push_back(source);
	}
	for (const auto &argument : arguments)
		text.append(argument.c_str(), argument.size() + 1);
	if (text.size() > command_room)
		return std::nullopt;
	for (char **variable = environ; variable && *variable; ++variable, ++header.environment)
		text.append(*variable, std::strlen(*variable) + 1);
	const std::string whole = std::string(reinterpret_cast<const char *>(&header), sizeof header) + numbers + text;
	int pair[2] = {-1, -1};
	const int file = ::memfd_create("raven-start", MFD_CLOEXEC), folder = ::open(".", O_PATH | O_CLOEXEC);
	const bool made = file >= 0 && folder >= 0 && ::pwrite(file, whole.data(), whole.size(), 0) == ssize_t(whole.size()) &&
		::socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair) == 0;
	passed[0] = pair[1];
	passed[1] = file;
	passed[2] = folder;
	const char byte = 'S';
	const bool sent = made && send_with(channel, &byte, 1, passed);
	for (int index = 0; index < 3; ++index)
		if (passed[size_t(index)] >= 0)
			::close(passed[size_t(index)]);
	PreparedStart start;
	start.news = pair[0];
	std::vector<int> process;
	if (sent && receive_with(start.news, &start.process, sizeof start.process, process) == ssize_t(sizeof start.process) && process.size() == 1) {
		start.descriptor = process[0];
		return start;
	}
	close_all(process);
	if (start.news >= 0)
		::close(start.news);
	return std::nullopt;
}

namespace {

// A request as its file holds it; false for one that is not whole or comes from another session, whose starts belong there.
struct Request {
	std::vector<int> targets;
	std::vector<std::string> arguments, environment;
	bool read(int file)
	{
		struct stat status{};
		Header header;
		if (::fstat(file, &status) != 0 || status.st_size < off_t(sizeof header))
			return false;
		std::string whole(size_t(status.st_size), '\0');
		if (::pread(file, whole.data(), whole.size(), 0) != ssize_t(whole.size()))
			return false;
		std::memcpy(&header, whole.data(), sizeof header);
		size_t at = sizeof header;
		if (header.session != ::getsid(0) || header.group != ::getpgrp() || header.descriptors > 3 + target_count ||
			header.descriptors * sizeof(int) > whole.size() - at)
			return false;
		targets.resize(header.descriptors);
		std::memcpy(targets.data(), whole.data() + at, targets.size() * sizeof(int));
		at += targets.size() * sizeof(int);
		const auto take = [&](std::vector<std::string> &into, uint32_t count) {
			for (; count && at < whole.size(); --count) {
				into.emplace_back(whole.c_str() + at);
				at += into.back().size() + 1;
			}
			return !count;
		};
		return take(arguments, header.arguments) && take(environment, header.environment) && !arguments.empty();
	}
};

// Makes the forked process what the ordinary start would be: its descriptors at their numbers, its folder, environment and arguments.
void become(Request &request, const std::vector<int> &received, int &argc, char **&argv)
{
	// Never freed: what runs as the process exits still reads the environment.
	auto &arguments = *new std::vector<std::string>(std::move(request.arguments));
	auto &environment = *new std::vector<std::string>(std::move(request.environment));
	auto &argument_list = *new std::vector<char *>, &environment_list = *new std::vector<char *>;
	for (size_t index = 0; index < request.targets.size(); ++index)
		::dup2(received[index + 3], request.targets[index]);
	for (int number = first_target; number < first_target + target_count; ++number)
		if (std::find(request.targets.begin(), request.targets.end(), number) == request.targets.end())
			::close(number);
	[[maybe_unused]] const int moved = ::fchdir(received[2]);
	close_all(received);
	for (auto &variable : environment)
		environment_list.push_back(variable.data());
	environment_list.push_back(nullptr);
	environ = environment_list.data();
	char *room = argv[0];
	const size_t size = size_t(argv[argc - 1] + std::strlen(argv[argc - 1]) - room);
	std::memset(room, 0, size);
	size_t at = 0;
	for (auto &argument : arguments) {
		if (argument.size() < size - at) {
			std::memcpy(room + at, argument.data(), argument.size());
			at += argument.size() + 1;
		}
		argument_list.push_back(argument.data());
	}
	argc = int(argument_list.size());
	argument_list.push_back(nullptr);
	argv = argument_list.data();
}

}

void serve_prepared_starts(int &argc, char **&argv, const std::vector<std::function<void()>> &steps)
{
	::syscall(SYS_close_range, host_channel + 1, ~0U, 0);
	::fcntl(host_channel, F_SETFD, FD_CLOEXEC);
	const int null = ::open("/dev/null", O_RDWR | O_CLOEXEC);
	for (int stream = 0; stream <= 2; ++stream)
		::dup2(null, stream);
	for (int number = first_target; number < first_target + target_count; ++number)
		::dup3(null, number, O_CLOEXEC);
	sigset_t children, previous;
	sigemptyset(&children);
	sigaddset(&children, SIGCHLD);
	::sigprocmask(SIG_BLOCK, &children, &previous);
	const int ended = ::signalfd(-1, &children, SFD_CLOEXEC | SFD_NONBLOCK);
	std::map<pid_t, int> starts;
	size_t step = 0;
	for (;;) {
		pollfd waiting[2]{{host_channel, POLLIN, 0}, {ended, POLLIN, 0}};
		const int ready = ::poll(waiting, 2, step < steps.size() ? 0 : starts.empty() ? idle_milliseconds() : -1);
		if (ready < 0)
			continue;
		if (ready == 0) {
			if (step == steps.size())
				::_exit(0);
			// A part that cannot be prepared is left to each start, which says what is wrong with it.
			try {
				steps[step++]();
			} catch (const std::exception &) {
			}
			continue;
		}
		if (waiting[1].revents) {
			signalfd_siginfo information;
			while (::read(ended, &information, sizeof information) > 0) {}
			int32_t status = 0;
			for (pid_t process; (process = ::waitpid(-1, &status, WNOHANG)) > 0;)
				if (const auto found = starts.find(process); found != starts.end()) {
					::send(found->second, &status, sizeof status, MSG_NOSIGNAL);
					::close(found->second);
					starts.erase(found);
				}
		}
		if (!waiting[0].revents)
			continue;
		char byte = 0;
		std::vector<int> received;
		// The last process that could ask is gone.
		if (receive_with(host_channel, &byte, 1, received) <= 0)
			::_exit(0);
		Request request;
		if (received.size() < 3 || !request.read(received[1]) || request.targets.size() + 3 != received.size()) {
			close_all(received);
			continue;
		}
		const pid_t process = ::fork();
		if (process == 0) {
			for (const auto &[other, news] : starts)
				::close(news);
			::close(host_channel);
			::close(ended);
			::close(null);
			::sigprocmask(SIG_SETMASK, &previous, nullptr);
			become(request, received, argc, argv);
			return;
		}
		// The process is this one's to reap, so its number is still its own when its descriptor is opened.
		const int descriptor = process > 0 ? int(::syscall(SYS_pidfd_open, process, 0)) : -1;
		if (descriptor >= 0 && send_with(received[0], &process, sizeof process, {descriptor})) {
			starts.emplace(process, received[0]);
			received[0] = -1;
		} else if (process > 0) {
			// Whoever asked does not know of it, and starts the program itself.
			::kill(process, SIGKILL);
		}
		close_all(received);
		if (descriptor >= 0)
			::close(descriptor);
	}
}

}
