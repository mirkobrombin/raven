#include "pseudo_console.h"

#include <array>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <initializer_list>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

namespace raven {

namespace {

// Writes it all, waiting for room; false once nobody reads or `closing` hangs up.
bool pass_on(int descriptor, const char *bytes, size_t size, int closing)
{
	while (size) {
		auto count = ::send(descriptor, bytes, size, MSG_NOSIGNAL | MSG_DONTWAIT);
		if (count < 0 && errno == ENOTSOCK)
			count = ::write(descriptor, bytes, size);
		if (count < 0 && errno == EAGAIN) {
			pollfd waits[2]{{descriptor, POLLOUT, 0}, {closing, 0, 0}};
			if ((::poll(waits, closing < 0 ? 1 : 2, -1) < 0 && errno != EINTR) || waits[1].revents)
				return false;
			continue;
		}
		if (count < 0 && errno == EINTR)
			continue;
		if (count <= 0)
			return false;
		bytes += count;
		size -= size_t(count);
	}
	return true;
}

void close_all(std::initializer_list<int *> descriptors)
{
	for (int *descriptor : descriptors) {
		if (*descriptor >= 0)
			::close(*descriptor);
		*descriptor = -1;
	}
}

}

std::shared_ptr<PseudoConsole> PseudoConsole::open(int columns, int rows, int input, int output)
{
	auto console = std::make_shared<PseudoConsole>();
	std::array<char, 64> name{};
	console->master = ::posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
	if (console->master < 0 || ::grantpt(console->master) || ::unlockpt(console->master) || ::ptsname_r(console->master, name.data(), name.size()))
		return nullptr;
	console->slave = ::open(name.data(), O_RDWR | O_NOCTTY | O_CLOEXEC);
	console->input = ::fcntl(input, F_DUPFD_CLOEXEC, 3);
	console->output = ::fcntl(output, F_DUPFD_CLOEXEC, 3);
	if (console->slave < 0 || console->input < 0 || console->output < 0 || !console->resize(columns, rows) || ::pipe2(console->closing, O_CLOEXEC))
		return nullptr;
	console->keys = std::thread([raw = console.get()] { raw->feed(); });
	console->screen = std::thread([raw = console.get()] { raw->show(); });
	return console;
}

PseudoConsole::~PseudoConsole()
{
	close_all({&closing[1]});
	if (keys.joinable())
		keys.join();
	// The programs in the console are told it went away before the last of their output is handed on.
	if (pid_t session = 0; master >= 0 && !::ioctl(master, TIOCGSID, &session) && session > 0)
		::kill(-session, SIGHUP);
	close_all({&slave});
	if (screen.joinable())
		screen.join();
	close_all({&master, &input, &output, &closing[0]});
}

bool PseudoConsole::resize(int columns, int rows)
{
	winsize window{};
	window.ws_col = static_cast<unsigned short>(columns);
	window.ws_row = static_cast<unsigned short>(rows);
	return !::ioctl(master, TIOCSWINSZ, &window);
}

void PseudoConsole::feed() const
{
	std::array<char, 4096> bytes;
	for (;;) {
		pollfd waits[2]{{input, POLLIN, 0}, {closing[0], 0, 0}};
		if (::poll(waits, 2, -1) < 0) {
			if (errno == EINTR)
				continue;
			return;
		}
		if (waits[1].revents)
			return;
		const auto count = ::read(input, bytes.data(), bytes.size());
		if (count < 0 && (errno == EINTR || errno == EAGAIN))
			continue;
		if (count <= 0 || !pass_on(master, bytes.data(), size_t(count), closing[0]))
			return;
	}
}

void PseudoConsole::show() const
{
	// How long the rest of the output is waited for once the console closes: a program that ignores the hang-up keeps the terminal.
	constexpr int last_words = 500;
	std::array<char, 16384> bytes;
	bool ending = false;
	for (;;) {
		pollfd waits[2]{{master, POLLIN, 0}, {ending ? -1 : closing[0], 0, 0}};
		const int ready = ::poll(waits, 2, ending ? last_words : -1);
		if (ready < 0 && errno != EINTR)
			return;
		if (!ready)
			return;
		if (waits[1].revents)
			ending = true;
		if (!(waits[0].revents & (POLLIN | POLLHUP | POLLERR)))
			continue;
		const auto count = ::read(master, bytes.data(), bytes.size());
		if (count < 0 && (errno == EINTR || errno == EAGAIN))
			continue;
		// Without the console's own hold on the terminal, the end of the last program in it ends the output.
		if (count <= 0 || !pass_on(output, bytes.data(), size_t(count), ending ? -1 : closing[0]))
			return;
	}
}

}
