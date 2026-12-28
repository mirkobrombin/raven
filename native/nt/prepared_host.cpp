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
constexpr int idle_milliseconds = 10000;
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
	return channel;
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

}
