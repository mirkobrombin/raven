#include "guest_listings.h"

#include "cpu/native_cpu.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>
#include <utility>

namespace raven {

namespace {

constexpr size_t rows = 64, pieces = 16, piece_size = 65536, table_size = 4096;

struct Row {
	uint64_t handle, entries, state, copied;
};
static_assert(sizeof(Row) == 32 && GuestListing::entry_size * GuestListing::capacity <= piece_size,
	"the rows' offsets are written into raven_prelude_next_file");

struct Table {
	std::mutex lock;
	bool tried = false;
	uint8_t *host = nullptr;
	uint64_t guest = 0;
	std::array<bool, rows> named{};
	std::array<bool, pieces> lent{};
	Row &row(size_t index) const { return reinterpret_cast<Row *>(host)[index]; }
};

Table &table()
{
	// It lives as long as the guest's memory, past the end of main.
	static auto *const shared = new Table;
	return *shared;
}

// Shares the memory with the guest at the first search that goes on; its pages are there once they are written.
bool ready(NativeProcess &process, Table &shared)
{
	if (std::exchange(shared.tried, true))
		return shared.guest;
	constexpr size_t size = table_size + pieces * piece_size;
	const int file = process.parallel() && process.mode() == NativeMode::x64 ? memfd_create("raven-listings", MFD_CLOEXEC) : -1;
	if (file < 0)
		return false;
	void *const view = ftruncate(file, off_t(size)) ? MAP_FAILED : mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
	if (view != MAP_FAILED) {
		shared.host = static_cast<uint8_t *>(view);
		shared.guest = process.map_descriptor(file, size);
	}
	close(file);
	return shared.guest;
}

}

}
