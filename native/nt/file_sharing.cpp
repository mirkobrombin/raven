#include "file_sharing.h"

#include <cerrno>
#include <ctime>
#include <string>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace raven {

namespace {

// A byte for each use, which those who use the file so hold a shared lock on, and after them one for each that somebody refuses to others.
constexpr int kinds = 3;

struct flock mark(int type, int place)
{
	struct flock lock{};
	lock.l_type = short(type);
	lock.l_whence = SEEK_SET;
	lock.l_start = off_t(file_marks + place);
	lock.l_len = 1;
	return lock;
}

// Whether another open file has a mark at the place. A file system without such locks has none.
bool marked(int descriptor, int place)
{
	auto lock = mark(F_WRLCK, place);
	return ::fcntl(descriptor, F_OFD_GETLK, &lock) == 0 && lock.l_type != F_UNLCK;
}

bool conflicts(int descriptor, const bool (&uses)[kinds], const bool (&refuses)[kinds])
{
	for (int kind = 0; kind < kinds; ++kind)
		if ((uses[kind] && marked(descriptor, kinds + kind)) || (refuses[kind] && marked(descriptor, kind)))
			return true;
	return false;
}

void set_marks(int descriptor, int type, const bool (&uses)[kinds], const bool (&refuses)[kinds])
{
	for (int kind = 0; kind < kinds; ++kind) {
		if (uses[kind]) {
			auto lock = mark(type, kind);
			(void)::fcntl(descriptor, F_OFD_SETLK, &lock);
		}
		if (refuses[kind]) {
			auto lock = mark(type, kinds + kind);
			(void)::fcntl(descriptor, F_OFD_SETLK, &lock);
		}
	}
}

}

FileUse FileUse::of_access(uint32_t access, uint32_t flags)
{
	constexpr uint32_t generic_all = 0x10000000, generic_execute = 0x20000000, generic_write = 0x40000000, generic_read = 0x80000000;
	constexpr uint32_t maximum_allowed = 0x02000000, delete_right = 0x10000, delete_on_close = 0x04000000;
	return {bool(access & (generic_read | generic_execute | generic_all | maximum_allowed | 0x21)), bool(access & (generic_write | generic_all | 6)),
		(access & (delete_right | generic_all)) || (flags & delete_on_close)};
}

bool share_file(int descriptor, FileUse use, FileUse others, int &holder)
{
	struct stat about{};
	// Who only asks what a file is neither disturbs anybody nor is disturbed.
	if (!use.any() || ::fstat(descriptor, &about) || !S_ISREG(about.st_mode))
		return true;
	const bool uses[kinds] = {use.read, use.write, use.remove}, refuses[kinds] = {!others.read, !others.write, !others.remove};
	int marker = descriptor;
	if (const int mode = ::fcntl(descriptor, F_GETFL); mode >= 0 && (mode & O_ACCMODE) == O_WRONLY) {
		holder = ::open(("/proc/self/fd/" + std::to_string(descriptor)).c_str(), O_RDONLY | O_CLOEXEC);
		if (holder >= 0)
			marker = holder;
	}
	for (int turn = 0;; ++turn) {
		if (conflicts(marker, uses, refuses))
			return false;
		set_marks(marker, F_RDLCK, uses, refuses);
		if (!conflicts(marker, uses, refuses))
			return true;
		// Another one left its marks between the look and these: both take theirs back, and one of them comes first the next time.
		set_marks(marker, F_UNLCK, uses, refuses);
		if (turn == 8)
			return false;
		const timespec pause{0, 50000L * (1 + (::getpid() + marker + turn * 7) % 13)};
		::nanosleep(&pause, nullptr);
	}
}

bool file_refuses(const std::filesystem::path &host, FileUse use)
{
	struct stat about{};
	if (::lstat(host.c_str(), &about) || !S_ISREG(about.st_mode))
		return false;
	const int descriptor = ::open(host.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
	if (descriptor < 0)
		return false;
	const bool uses[kinds] = {use.read, use.write, use.remove}, refuses[kinds] = {};
	const bool refused = conflicts(descriptor, uses, refuses);
	::close(descriptor);
	return refused;
}

}
