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

// The bar was drawn as part of the frame: the program may draw it over. What it leaves to the default procedure stays, and an item it
// leaves after drawing the bar itself is drawn on top of that.
void NativeWindows::draw_menu_bar(uint64_t handle)
{
	const auto *window = std::as_const(objects).window(handle);
	const auto thread = environment.thread_id();
	if (!window || !window->menu || !window->bitmap || window->parent || !themed() || (window->thread && thread && window->thread != thread))
		return;
	const auto handle_of_menu = window->menu;
	const auto rects = menu_bar_items(*window);
	const auto bar = frame_layout(*window).menu_bar;
	const Layout layout{process.mode() == NativeMode::x86 ? size_t(4) : size_t(8)};
	const auto saved = drawn_bar;
	with_menu_bar(handle, [&](uint64_t block, uint64_t dc) {
		const auto describe = [&](std::vector<uint8_t> &bytes, size_t at) {
			put(bytes, at, handle_of_menu, layout.pointer);
			put(bytes, at + layout.pointer, dc, layout.pointer);
			put(bytes, at + 2 * layout.pointer, bar_flags, 4);
		};
		std::vector<uint8_t> whole(layout.bar_size(), 0);
		describe(whole, 0);
		process.write_memory(block, whole);
		drawn_bar = {handle, 0, false};
		send(handle, draw_bar, 0, block);
		const bool own = !drawn_bar.by_default;
		for (size_t index = 0; index < rects.size() && rects[index].right <= bar.right; ++index) {
			const auto *menu = objects.menu(handle_of_menu);
			if (!menu || index >= menu->items.size() || !std::as_const(objects).window(handle))
				break;
			const auto &entry = menu->items[index];
			const bool open = open_menu_item && open_menu_window == handle && *open_menu_item == index;
			const uint32_t state = (open ? item_open : 0) | (entry.state & 3 ? item_gray | item_off : 0) | (active == handle ? 0 : window_inactive) |
				(open_menu_window == handle ? 0 : no_underlines);
			const size_t after = layout.draw_size(), item = after + layout.bar_size();
			std::vector<uint8_t> bytes(item + Layout::item_size, 0);
			put(bytes, 0, menu_control, 4);
			put(bytes, 8, entry.id, 4);
			put(bytes, 12, 1, 4);
			put(bytes, 16, state, 4);
			put(bytes, layout.draw_menu(), handle_of_menu, layout.pointer);
			put(bytes, layout.draw_menu() + layout.pointer, dc, layout.pointer);
			const auto &rect = rects[index];
			const int32_t place[4] = {rect.left, rect.top, rect.right, rect.bottom};
			std::memcpy(bytes.data() + layout.draw_rectangle(), place, sizeof place);
			describe(bytes, after);
			put(bytes, item, index, 4);
			process.write_memory(block, bytes);
			drawn_bar = {own ? handle : 0, index, false};
			send(handle, draw_item, 0, block);
		}
	});
	drawn_bar = saved;
}

// The default procedure's part of the messages above.
void NativeWindows::default_menu_bar(uint64_t handle, uint32_t message)
{
	if (message == draw_bar)
		drawn_bar.by_default = true;
	const auto *window = std::as_const(objects).window(handle);
	auto *bitmap = message == draw_item && window && drawn_bar.window == handle ? objects.bitmap(window->bitmap) : nullptr;
	if (!bitmap || !bitmap->shared || bitmap->depth != 32)
		return;
	Canvas canvas{bitmap->pixels().data(), int32_t(bitmap->width), int32_t(bitmap->height)};
	const auto rects = menu_bar_items(*window);
	if (drawn_bar.item < rects.size())
		paint_menu_item(handle, *window, canvas, drawn_bar.item, rects[drawn_bar.item]);
}

}
