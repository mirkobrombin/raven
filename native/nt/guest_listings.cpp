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

std::unique_ptr<GuestListing> GuestListing::open(NativeProcess &process, uint64_t handle)
{
	auto &shared = table();
	std::lock_guard guard(shared.lock);
	const size_t row = size_t(handle >> 2) % rows;
	if (!handle || !ready(process, shared) || shared.named[row])
		return nullptr;
	const auto piece = std::find(shared.lent.begin(), shared.lent.end(), false);
	if (piece == shared.lent.end())
		return nullptr;
	*piece = shared.named[row] = true;
	const auto index = size_t(piece - shared.lent.begin());
	auto &words = shared.row(row);
	words.entries = shared.guest + table_size + index * piece_size;
	words.copied = 0;
	__atomic_store_n(&words.state, uint64_t(0), __ATOMIC_RELEASE);
	__atomic_store_n(&words.handle, handle, __ATOMIC_RELEASE);
	return std::unique_ptr<GuestListing>(new GuestListing(row, index));
}

void GuestListing::join(NativeProcess &process)
{
	process.set_thread_listings(table().guest);
}

GuestListing::~GuestListing()
{
	auto &shared = table();
	__atomic_store_n(&shared.row(row).handle, uint64_t(0), __ATOMIC_SEQ_CST);
	uint32_t count = 0;
	const bool free = !lost && taken(count);
	std::lock_guard guard(shared.lock);
	if (free)
		shared.lent[piece] = shared.named[row] = false;
}

uint8_t *GuestListing::entries() const
{
	return table().host + table_size + piece * piece_size;
}

void GuestListing::offer(uint32_t count)
{
	__atomic_store_n(&table().row(row).state, uint64_t(count) << 32, __ATOMIC_SEQ_CST);
}

bool GuestListing::taken(uint32_t &count)
{
	auto &words = table().row(row);
	const uint64_t state = __atomic_exchange_n(&words.state, uint64_t(0), __ATOMIC_SEQ_CST);
	count = std::min(uint32_t(state), uint32_t(state >> 32));
	const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(20);
	while (__atomic_load_n(&words.copied, __ATOMIC_ACQUIRE) < count) {
		if (std::chrono::steady_clock::now() >= until) {
			lost = true;
			return false;
		}
		std::this_thread::yield();
	}
	__atomic_store_n(&words.copied, uint64_t(0), __ATOMIC_RELAXED);
	return true;
}

}
