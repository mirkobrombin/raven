#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

namespace raven {

// One format on the clipboard, in the order in which the formats came.
struct ClipboardFormat {
	uint32_t format = 0;
	// The format this one is made from when a program asks for it; zero for one that a program put there.
	uint32_t from = 0;
	// What the bytes are: memory, or one of the graphics objects (the numbers are those of the guest's user32).
	uint32_t kind = 0;
	// The bytes, by the number of their file; zero while the owner is still to render them.
	uint64_t serial = 0;
};

// The clipboard that the processes of a prefix share, as the programs of a Windows session share theirs.
struct ClipboardState {
	uint32_t sequence = 1;
	// The sequence that the viewer and the listeners were last told of.
	uint32_t told = 1;
	bool open = false;
	uint32_t open_process = 0, open_thread = 0;
	uint64_t open_window = 0;
	uint32_t owner_process = 0;
	uint64_t owner = 0, viewer = 0;
	// The process whose request the owner is rendering a format for: what is put on the clipboard meanwhile is no change of it.
	uint32_t rendering = 0;
	uint64_t last_serial = 0;
	// The sum of what a client of the host's desktop copied last, by which another process knows it when it sees the same selection.
	uint64_t host_sum = 0;
	std::vector<uint64_t> listeners;
	std::vector<ClipboardFormat> formats;

	ClipboardFormat *find(uint32_t format);
	// Takes away what the owner never rendered, and what would be made from it.
	void drop_promises();
};

class ClipboardStore {
public:
	ClipboardStore() = default;
	~ClipboardStore();
	ClipboardStore(const ClipboardStore &) = delete;
	ClipboardStore &operator=(const ClipboardStore &) = delete;
	// Runs `use` on the state with the clipboard locked, and keeps the state when it says that it changed it. What processes that ended
	// left open or promised is gone from it.
	void with(const std::function<bool(ClipboardState &)> &use);
	ClipboardState look();
	// The bytes of a format, in a file of their own. Both are called from within `with`, which removes the files nothing names any more.
	uint64_t keep(ClipboardState &state, std::span<const uint8_t> bytes);
	std::optional<std::vector<uint8_t>> bytes(uint64_t serial);

private:
	std::mutex lock;
	int file = -1;
	bool opened = false;
	ClipboardState own;
	std::vector<std::pair<uint64_t, std::vector<uint8_t>>> own_bytes;
	void open();
	bool living(uint32_t process) const;
	bool clean(ClipboardState &state) const;
	void discard(const ClipboardState &before, const ClipboardState &after);
};

}
