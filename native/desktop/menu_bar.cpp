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

// Asks the program for the size of each item, offering its own; asked again only once something about the bar has changed.
void NativeWindows::measure_menu_bar(uint64_t handle)
{
	auto *window = objects.window(handle);
	const auto *menu = window && !window->parent ? objects.menu(window->menu) : nullptr;
	const auto thread = environment.thread_id();
	if (!menu || !themed() || (window->thread && thread && window->thread != thread))
		return;
	std::u16string key(reinterpret_cast<const char16_t *>(&window->menu), 4);
	key += char16_t(metrics_of(*window).dpi);
	for (const auto &item : menu->items)
		key += item.text + u'\0';
	if (window->menu_measured == key)
		return;
	window->menu_measured = key;
	window->menu_sizes.clear();
	const auto rects = menu_bar_items(*window);
	const auto handle_of_menu = window->menu;
	std::vector<std::pair<int32_t, int32_t>> sizes;
	const Layout layout{process.mode() == NativeMode::x86 ? size_t(4) : size_t(8)};
	with_menu_bar(handle, [&](uint64_t block, uint64_t dc) {
		for (size_t index = 0; index < rects.size(); ++index) {
			const auto *bar = objects.menu(handle_of_menu);
			if (!bar || index >= bar->items.size() || !std::as_const(objects).window(handle))
				return;
			const size_t after = layout.measure_size(), item = after + layout.bar_size();
			std::vector<uint8_t> bytes(item + Layout::item_size, 0);
			put(bytes, 0, menu_control, 4);
			put(bytes, 8, bar->items[index].id, 4);
			put(bytes, 12, uint32_t(rects[index].right - rects[index].left), 4);
			put(bytes, 16, uint32_t(rects[index].bottom - rects[index].top), 4);
			put(bytes, after, handle_of_menu, layout.pointer);
			put(bytes, after + layout.pointer, dc, layout.pointer);
			put(bytes, after + 2 * layout.pointer, bar_flags, 4);
			put(bytes, item, index, 4);
			process.write_memory(block, bytes);
			send(handle, measure_item, 0, block);
			const auto answer = process.read_memory(block + 12, 8);
			int32_t size[2];
			std::memcpy(size, answer.data(), sizeof size);
			sizes.emplace_back(std::clamp(size[0], 0, 4096), std::clamp(size[1], 0, 1024));
		}
	});
	window = objects.window(handle);
	if (window && window->menu == handle_of_menu && sizes.size() == rects.size())
		window->menu_sizes = std::move(sizes);
}
