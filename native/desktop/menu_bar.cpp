#include "windows.h"
#include "canvas.h"

#include <algorithm>
#include <cstring>

// The messages through which a program sizes and draws the menu bar of its window under the visual styles. No Microsoft header has them;
// their structures are the ones the UAHMenuBar sample of win32-custom-menubar-aero-theme describes. A program that leaves them to the
// default procedure gets the bar as the frame draws it.

namespace raven {

using namespace paint;

namespace {

constexpr uint32_t draw_bar = 0x91, draw_item = 0x92, measure_item = 0x94;
constexpr uint32_t menu_control = 1, item_open = 1, item_gray = 2, item_off = 4, window_inactive = 0x80, no_underlines = 0x100;
constexpr uint32_t bar_flags = 0xa00;

// Where things lie in the structures, whose handles are as wide as the program's.
struct Layout {
	size_t pointer;
	// DRAWITEMSTRUCT: five numbers, the menu, the context, the rectangle and the item's data.
	size_t draw_menu() const { return pointer == 8 ? 24 : 20; }
	size_t draw_rectangle() const { return draw_menu() + 2 * pointer; }
	size_t draw_size() const { return draw_rectangle() + 16 + pointer; }
	// MEASUREITEMSTRUCT: five numbers and the item's data.
	size_t measure_size() const { return pointer == 8 ? 32 : 24; }
	// The menu, the context and the flags, and after them the place of the item and room for the sizes of its parts.
	size_t bar_size() const { return pointer == 8 ? 24 : 12; }
	static constexpr size_t item_size = 56;
};

void put(std::vector<uint8_t> &bytes, size_t at, uint64_t value, size_t size)
{
	std::memcpy(bytes.data() + at, &value, size);
}

}

int32_t NativeWindows::menu_bar_height(const DesktopWindow &window) const
{
	const auto metrics = metrics_of(window);
	int32_t height = 0;
	for (const auto &size : window.menu_sizes)
		height = std::max(height, size.second);
	return !window.menu ? 0 : height ? height : metrics.scaled(metrics.menu);
}

// Runs the messages of a menu bar with their structure in memory of the program and a context over the whole window.
template <typename Messages> void NativeWindows::with_menu_bar(uint64_t handle, const Messages &messages)
{
	const auto *window = std::as_const(objects).window(handle);
	DesktopDC device{window->bitmap, window->bitmap, handle};
	device.leased = true;
	if (window->bitmap)
		objects.configure_window_dc(handle, device, true);
	const auto font = objects.add(DesktopFont{interface_font(metrics_of(*window))});
	device.font = font;
	const auto dc = objects.add(device);
	const auto block = process.lend_memory(4096);
	const auto done = [&] {
		process.return_memory(block);
		objects.erase(dc);
		objects.erase(font);
	};
	try {
		messages(block, dc);
	} catch (...) {
		done();
		throw;
	}
	done();
}
