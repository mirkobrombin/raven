#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

namespace raven {

class NativeProcess;

// The entries of a file search a guest takes itself, as Windows gives a search its entries a buffer at a time: the runtime lays the next
// ones out in memory the guest shares, and FindNextFileW copies one without a call until they are used up (raven_prelude_next_file).
//
// The shared memory is a table of rows, one for each value of a handle's bits 2 to 7, and pieces the entries lie in. A row is {handle, the
// guest address of the entries, state, copied}: the state counts the entries taken in its low half and holds how many there are in its
// high half, so taking one is a single locked addition; `copied` counts those the guest has finished copying.
class GuestListing {
public:
	static constexpr size_t entry_size = 592, capacity = 110;
	// Memory for the entries of the search `handle` names; null where the guest takes none itself, or no row or piece is free.
	static std::unique_ptr<GuestListing> open(NativeProcess &process, uint64_t handle);
	~GuestListing();
	GuestListing(const GuestListing &) = delete;
	GuestListing &operator=(const GuestListing &) = delete;
	// Lets the calling thread take entries itself from now on.
	static void join(NativeProcess &process);
	// Where the entries go, `capacity` at the most, and how many of them the guest may take. Only after `taken`.
	uint8_t *entries() const;
	void offer(uint32_t count);
	// Takes back what is left and tells how many the guest took. False when a thread of the guest has not finished copying one, stopped
	// in the middle of it: the memory is then used no more.
	bool taken(uint32_t &count);

private:
	GuestListing(size_t row, size_t piece) : row(row), piece(piece) {}
	size_t row, piece;
	bool lost = false;
};

}
