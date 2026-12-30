#include "cursor_picture.h"
#include "foreign_surface.h"
#include "windows.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <unistd.h>

// A window of one process inside, or owned by, a window of another: a page engine whose view lies in the window of the program that
// started it, with its drop-down lists. The window system of the host lets no program put a surface into another's, so the process that
// owns the outer window, the holder, shows the guests: they are drawn into shared pixels, the holder lays those in its frame, shows the
// guests' popups over it and hands on the input that is theirs. In the guest's process the holder's window stands in under its own handle,
// with its place and size, so positions, ancestry and clipping work as among windows of one process.
namespace raven {

namespace {

// Beyond the numbers of messages, so no program sends one.
constexpr uint32_t guest_message = 0x52470001;

enum GuestNews : uint64_t {
	// Sent to the holder's window: where its client area is on the screen.
	news_enter = 1,
	// Posted to the holder's window by the guest's process: the guests shown in it, a popup and its place, the guest that takes the
	// keyboard, the holder's window that takes it, the pointer's shape, the window that captured the pointer.
	news_places, news_popup, news_focus, news_focus_holder, news_cursor, news_capture,
	// Posted to a guest or a popup by the holder: where the holder's client area is, an input event, the holder's window is gone.
	news_holder, news_event, news_ended,
	// Posted to the guest with the keyboard: a key SendInput types.
	news_typed,
	// Posted to any window of another process: SetWindowPos and ShowWindow. Sent to one: SetParent, with the new parent.
	news_place, news_show, news_adopt,
	// Posted to the holder's window: a drop-down menu of a guest, and where the guest with the keyboard composes text.
	news_menu, news_text,
};

template<class T> void pack(std::vector<uint8_t> &data, const T &value)
{
	const auto *bytes = reinterpret_cast<const uint8_t *>(&value);
	data.insert(data.end(), bytes, bytes + sizeof(value));
}

// Reads what pack wrote; false when the message ends before.
struct Unpacker {
	const std::vector<uint8_t> &data;
	size_t at = 0;
	template<class T> bool take(T &value)
	{
		if (data.size() - at < sizeof(value))
			return false;
		std::memcpy(&value, data.data() + at, sizeof(value));
		at += sizeof(value);
		return true;
	}
	size_t left() const { return data.size() - at; }
};

// A menu a guest shows, changed or, without a size, closed: its number in the guest's process, the guest, and its place on the surface of
// `parent`: the holder's client area, a popup of the guest's, or the menu it opens from.
struct PackedMenu {
	uint64_t menu = 0, guest = 0, parent = 0;
	int32_t x = 0, y = 0, width = 0, height = 0;
};

uint64_t lent_menu_key(uint32_t process_id, uint64_t menu) { return uint64_t(process_id) << 32 | uint32_t(menu); }

struct PackedEvent {
	uint64_t wparam = 0, lparam = 0;
	uint32_t kind = 0, message = 0, held = 0, keymap = 0;
	int32_t x = 0, y = 0;
	// The menu the event is for, by its number.
	uint64_t menu = 0;
	// The lengths of the two texts of a composition, which follow the keymap, and its cursor.
	uint32_t committed = 0, preedit = 0;
	int32_t cursor_begin = -1, cursor_end = -1;
};

DesktopRect client_of(const DesktopWindow &window)
{
	return {window.x, window.y, window.x + window.width, window.y + window.height};
}

DesktopRect common(const DesktopRect &a, const DesktopRect &b)
{
	return {std::max(a.left, b.left), std::max(a.top, b.top), std::min(a.right, b.right), std::min(a.bottom, b.bottom)};
}

bool empty(const DesktopRect &rect) { return rect.right <= rect.left || rect.bottom <= rect.top; }

DesktopRect moved(const DesktopRect &rect, int32_t dx, int32_t dy)
{
	return {rect.left + dx, rect.top + dy, rect.right + dx, rect.bottom + dy};
}

}

const DesktopWindow *NativeWindows::own_window(uint64_t handle) const
{
	const auto *window = std::as_const(objects).window(handle);
	return window && !window->stand_in ? window : nullptr;
}

// The top-level window a window lies in, which is another process's for a guest.
uint64_t NativeWindows::outer_root(uint64_t handle) const
{
	auto root = objects.window_root(handle);
	if (own_window(root))
		return root;
	for (unsigned depth = 0; depth < 64 && root; ++depth) {
		const auto traits = foreign_window_traits(root);
		if (!traits || !traits->parent)
			break;
		root = traits->parent;
	}
	return root;
}

bool NativeWindows::inside_window(uint64_t parent, uint64_t handle) const
{
	for (unsigned depth = 0; depth < 64 && handle; ++depth) {
		const auto *window = own_window(handle);
		const auto traits = window ? std::nullopt : foreign_window_traits(handle);
		handle = window ? window->parent : traits ? traits->parent : 0;
		if (handle && handle == parent)
			return true;
	}
	return false;
}

bool NativeWindows::tell_guest(uint64_t window, uint64_t news, const std::vector<uint8_t> &data)
{
	return post_foreign_message(window, guest_message, news, uint64_t(::getpid()), data);
}

bool NativeWindows::stand_in_for(uint64_t handle)
{
	if (const auto *known = std::as_const(objects).window(handle))
		return !known->destroying;
	const auto size = foreign_window_size(handle);
	const auto traits = foreign_window_traits(handle);
	if (!size || !traits)
		return false;
	// A holder that does not answer in time says where it is once it reads its messages.
	const auto corner = send_foreign(handle, guest_message, news_enter, uint64_t(::getpid()), std::chrono::seconds(1)).value_or(0);
	if (const auto *known = std::as_const(objects).window(handle))
		return !known->destroying;
	DesktopWindow record{0, 0, {}, int32_t(uint32_t(corner)), int32_t(uint32_t(corner >> 32)), int32_t(size->first), int32_t(size->second)};
	record.stand_in = true;
	record.linked = false;
	record.painted = record.presented = true;
	record.visible = traits->visible;
	record.style = traits->style;
	record.ex_style = traits->ex_style;
	record.thread = environment.thread_id();
	record.dpi_context = context_of_new_window();
	if (!objects.add(std::move(record), handle))
		return false;
	holders[handle] = {};
	return true;
}

void NativeWindows::drop_stand_in(uint64_t handle)
{
	if (capture == handle)
		capture = 0;
	release_surface(handle);
	erase_window(handle);
	holders.erase(handle);
	withdraw_drawing(handle, uint32_t(::getpid()));
}

// Copies the part of a window's frame that changed into the pixels the holder reads; a surface made anew takes the whole.
bool NativeWindows::lend_frame(uint64_t handle, std::shared_ptr<ForeignSurface> &surface, uint32_t width, uint32_t height,
	std::span<const uint8_t> pixels, std::optional<DesktopRect> part)
{
	const DesktopRect whole{0, 0, int32_t(width), int32_t(height)};
	if (!surface || surface->width != width || surface->height != height) {
		surface = ForeignSurface::open_for_drawing(handle, width, height, uint32_t(::getpid()));
		part.reset();
	}
	if (!surface)
		return false;
	const auto area = part ? common(*part, whole) : whole;
	const size_t stride = size_t(width) * 4;
	auto target = surface->pixels->data();
	for (int32_t row = area.top; row < area.bottom && area.left < area.right; ++row) {
		const size_t at = size_t(row) * stride + size_t(area.left) * 4;
		std::memcpy(target + at, pixels.data() + at, size_t(area.right - area.left) * 4);
	}
	surface->publish_frame();
	return true;
}

void NativeWindows::present_stand_in(uint64_t handle)
{
	surface_dc(handle);
	paint_child_frames(handle);
	paint_scrollbars(handle);
	const auto found = holders.find(handle);
	const auto *window = std::as_const(objects).window(handle);
	const auto *bitmap = window ? objects.bitmap(window->bitmap) : nullptr;
	if (found == holders.end() || !bitmap)
		return;
	lend_frame(handle, found->second.surface, bitmap->width, bitmap->height, bitmap->pixels(), presenting);
	tell_places(handle, found->second);
}

void NativeWindows::present_guest_popup(uint64_t handle, uint64_t holder, const DesktopBitmap &bitmap, std::span<const uint8_t> pixels)
{
	const auto place = std::as_const(objects).window(handle)->outer;
	auto &popup = lent_popups[handle];
	if (!lend_frame(handle, popup.surface, bitmap.width, bitmap.height, pixels, presenting))
		return;
	const bool clear = clear_windows.contains(handle);
	if (popup.holder == holder && popup.place == place && popup.clear == clear)
		return;
	popup.holder = holder;
	popup.place = place;
	popup.clear = clear;
	std::vector<uint8_t> data;
	pack(data, handle);
	pack(data, place);
	pack(data, uint32_t(clear));
	tell_guest(holder, news_popup, data);
}

void NativeWindows::hide_guest_popup(uint64_t handle)
{
	const auto found = lent_popups.find(handle);
	if (found == lent_popups.end())
		return;
	std::vector<uint8_t> data;
	pack(data, handle);
	pack(data, DesktopRect{});
	pack(data, uint32_t(0));
	tell_guest(found->second.holder, news_popup, data);
	lent_popups.erase(found);
	withdraw_drawing(handle, uint32_t(::getpid()));
}

void NativeWindows::tell_places(uint64_t handle, Holder &holder)
{
	const auto *window = std::as_const(objects).window(handle);
	std::vector<GuestPlace> places;
	for (const auto child : objects.child_windows(handle))
		if (const auto *record = std::as_const(objects).window(child); record->visible && !empty(record->outer))
			places.push_back({child, moved(record->outer, -window->x, -window->y)});
	if (places == holder.told)
		return;
	std::vector<uint8_t> data;
	for (const auto &place : places)
		pack(data, place);
	tell_guest(handle, news_places, data);
	holder.told = std::move(places);
}

// Lays a guest's part of the pixels its process drew over the holder's client area into the frame of the holder's root, inside every
// window that holds it.
void NativeWindows::lay_guest(uint64_t holder, const DesktopRect &place, const uint8_t *pixels, uint32_t width, uint32_t height)
{
	const auto *window = std::as_const(objects).window(holder);
	const auto root = objects.window_root(holder);
	if (!window || !root || !objects.window_visible(holder))
		return;
	surface_dc(root);
	const auto *top = std::as_const(objects).window(root);
	window = std::as_const(objects).window(holder);
	const auto *bitmap = top ? objects.bitmap(top->bitmap) : nullptr;
	if (!window || !bitmap || !bitmap->shared)
		return;
	auto area = moved(common(place, {0, 0, int32_t(width), int32_t(height)}), window->x, window->y);
	for (auto above = holder; above;) {
		const auto *outer = std::as_const(objects).window(above);
		area = common(area, client_of(*outer));
		above = outer->parent;
	}
	area = common(area, moved({0, 0, int32_t(bitmap->width), int32_t(bitmap->height)}, top->outer.left, top->outer.top));
	if (empty(area))
		return;
	const size_t stride = size_t(bitmap->width) * 4, columns = size_t(area.right - area.left);
	auto target = bitmap->shared->data();
	for (int32_t row = area.top; row < area.bottom; ++row) {
		auto *line = target + size_t(row - top->outer.top) * stride + size_t(area.left - top->outer.left) * 4;
		std::memcpy(line, pixels + (size_t(row - window->y) * width + size_t(area.left - window->x)) * 4, columns * 4);
		for (size_t column = 0; column < columns; ++column)
			line[column * 4 + 3] = 0xff;
	}
	dirty_roots.insert(root);
	dirty_whole.insert(root);
}

void NativeWindows::import_guest_frames(bool poll)
{
	for (auto &[key, drawing] : guest_drawings) {
		const auto holder = key.first;
		const auto process_id = key.second;
		// What the holder's program drew over its guests since is covered again.
		const bool again = dirty_roots.contains(objects.window_root(holder));
		if (!poll && !again)
			continue;
		if (again)
			drawing.seen = 0;
		take_foreign_frame(holder, drawing.seen, [&](const uint8_t *pixels, uint32_t width, uint32_t height) {
			for (const auto &[window, guest] : guests)
				if (guest.holder == holder && guest.process == process_id && !guest.popup)
					lay_guest(holder, guest.place, pixels, width, height);
		}, process_id);
	}
	if (!poll)
		return;
	for (auto &[window, guest] : guests) {
		const auto &show = guest.menu ? presentation.popup : presentation.owned_popup;
		if (!guest.popup || !show)
			continue;
		const auto root = objects.window_root(guest.holder);
		const auto *top = std::as_const(objects).window(root);
		if (!top || !objects.window_visible(root))
			continue;
		const auto above = guests.find(guest.parent);
		const auto corner = above != guests.end() ? above->second.place : top->outer;
		const auto parent = above != guests.end() ? above->first : root;
		take_foreign_frame(window, guest.seen, [&, handle = window, place = guest.place, menu = guest.menu != 0](const uint8_t *pixels,
			uint32_t width, uint32_t height) {
			try {
				show(handle, parent, place.left - corner.left, place.top - corner.top, width, height, {pixels, size_t(width) * height * 4});
			} catch (const std::exception &) {
				// A menu the host does not show is closed, or its program would wait for a choice nobody can make.
				if (menu)
					send_guest_event(handle, {handle, 0, 0, 0, DesktopEventKind::popup_done});
			}
		}, guest.process);
	}
}

void NativeWindows::take_places(uint64_t holder, uint32_t process_id, const std::vector<uint8_t> &data)
{
	std::map<uint64_t, DesktopRect> places;
	Unpacker reader{data};
	for (GuestPlace place; reader.take(place);)
		places[place.window] = place.place;
	const auto *window = std::as_const(objects).window(holder);
	const auto uncovered = [&](const DesktopRect &place) { expose(holder, moved(place, window->x, window->y), 0); };
	for (auto entry = guests.begin(); entry != guests.end();) {
		auto &[handle, guest] = *entry;
		const auto place = places.find(handle);
		if (guest.holder != holder || guest.process != process_id || guest.popup || (place != places.end() && place->second == guest.place)) {
			++entry;
			continue;
		}
		uncovered(guest.place);
		if (place == places.end()) {
			forget_guest(handle);
			entry = guests.erase(entry);
		} else
			(entry++)->second.place = place->second;
	}
	for (const auto &[handle, place] : places)
		guests.try_emplace(handle, Guest{holder, process_id, place});
	guest_drawings[{holder, process_id}].seen = 0;
	// A guest may ask for the keyboard, and say where it composes text, before its place comes.
	tell_text_place();
}

void NativeWindows::take_popup(uint64_t holder, uint32_t process_id, const std::vector<uint8_t> &data)
{
	Unpacker reader{data};
	uint64_t handle = 0;
	DesktopRect place;
	uint32_t clear = 0;
	if (!reader.take(handle) || !reader.take(place) || !reader.take(clear) || own_window(handle))
		return;
	if (empty(place)) {
		forget_guest(handle);
		guests.erase(handle);
		if (presentation.remove)
			presentation.remove(handle);
		return;
	}
	if (presentation.translucent)
		presentation.translucent(handle, clear != 0);
	guests[handle] = {holder, process_id, place, true, 0};
	// Its process learns from here on where the holder is, as it does for a guest inside it.
	guest_drawings.try_emplace({holder, process_id});
}

bool NativeWindows::shown_by_holder(uint64_t window) const
{
	const auto root = objects.window_root(window);
	return holders.contains(root) || lent_popups.contains(root);
}

uint64_t NativeWindows::menu_on_holder(uint64_t parent) const
{
	if (holders.contains(parent))
		return parent;
	if (const auto menu = lent_menus.find(parent); menu != lent_menus.end())
		return menu->second.holder;
	const auto popup = lent_popups.find(parent);
	return popup != lent_popups.end() ? popup->second.holder : 0;
}

bool NativeWindows::lend_menu(const MenuPopup &popup)
{
	const auto holder = menu_on_holder(popup.parent);
	if (!holder)
		return false;
	auto &lent = lent_menus[popup.handle];
	if (!lend_frame(popup.handle, lent.surface, uint32_t(popup.width), uint32_t(popup.height), popup.pixels, std::nullopt) || lent.holder)
		return true;
	lent.holder = holder;
	const auto guest = guest_of(open_menu_window);
	std::vector<uint8_t> data;
	pack(data, PackedMenu{popup.handle, guest ? guest : open_menu_window,
		lent_menus.contains(popup.parent) ? lent_menu_key(uint32_t(::getpid()), popup.parent) : popup.parent, popup.x, popup.y, popup.width, popup.height});
	tell_guest(holder, news_menu, data);
	return true;
}

bool NativeWindows::take_back_menu(uint64_t handle)
{
	const auto found = lent_menus.find(handle);
	if (found == lent_menus.end())
		return false;
	std::vector<uint8_t> data;
	pack(data, PackedMenu{handle});
	tell_guest(found->second.holder, news_menu, data);
	lent_menus.erase(found);
	withdraw_drawing(handle, uint32_t(::getpid()));
	return true;
}

void NativeWindows::take_menu(uint64_t holder, uint32_t process_id, const std::vector<uint8_t> &data)
{
	Unpacker reader{data};
	PackedMenu menu;
	const auto *window = std::as_const(objects).window(holder);
	if (!reader.take(menu) || !window)
		return;
	const auto key = lent_menu_key(process_id, menu.menu);
	if (menu.width <= 0 || menu.height <= 0) {
		forget_guest(key);
		if (guests.erase(key) && presentation.remove)
			presentation.remove(key);
		return;
	}
	const auto above = guests.find(menu.parent);
	if (menu.parent != holder && above == guests.end())
		return;
	const int32_t x = menu.x + (above != guests.end() ? above->second.place.left : window->x),
		y = menu.y + (above != guests.end() ? above->second.place.top : window->y);
	// A guest without the keyboard has not heard of its layout, and its menu takes the keys.
	if (!guest_focus && !open_guest_menu() && !host_keymap.empty()) {
		guests[key] = {holder, process_id, {}, true, 0, menu.guest};
		DesktopEvent layout{0, 0, 0, 0, DesktopEventKind::keymap};
		layout.keymap = host_keymap;
		send_guest_event(key, layout);
	}
	guests[key] = {holder, process_id, {x, y, x + menu.width, y + menu.height}, true, 0, menu.guest, menu.parent};
	guest_drawings.try_emplace({holder, process_id});
}

// The menus of a process that is gone, the one opened last first, as a compositor wants popups closed.
void NativeWindows::drop_guest_menus(uint64_t holder, uint32_t process_id)
{
	for (auto entry = guests.end(); entry != guests.begin();) {
		--entry;
		const auto key = entry->first;
		if (!entry->second.menu || entry->second.holder != holder || (process_id && entry->second.process != process_id))
			continue;
		forget_guest(key);
		entry = guests.erase(entry);
		if (presentation.remove)
			presentation.remove(key);
	}
}

uint64_t NativeWindows::open_guest_menu() const
{
	for (auto entry = guests.rbegin(); entry != guests.rend(); ++entry)
		if (entry->second.menu)
			return entry->first;
	return 0;
}

// A guest that is gone holds neither the pointer nor the keyboard.
void NativeWindows::forget_guest(uint64_t handle)
{
	if (guest_pointer == handle) {
		guest_pointer = 0;
		show_cursor();
	}
	if (guest_pressed == handle)
		guest_pressed = 0;
	if (guest_capture == handle)
		guest_capture = 0;
	if (guest_focus == handle) {
		guest_focus = 0;
		tell_text_place(true);
	}
}

uint64_t NativeWindows::answer_guest(uint64_t window, uint64_t news, uint64_t value)
{
	if (news == news_adopt)
		return set_parent(window, value);
	const auto *record = std::as_const(objects).window(window);
	if (news != news_enter || !record)
		return 0;
	return uint32_t(record->x) | (uint64_t(uint32_t(record->y)) << 32);
}

bool NativeWindows::guest_question(uint32_t message) { return message == guest_message; }

void NativeWindows::take_guest_news(uint64_t window, uint64_t news, uint64_t sender, const std::vector<uint8_t> &data)
{
	const auto process_id = uint32_t(sender);
	Unpacker reader{data};
	switch (news) {
	case news_places: take_places(window, process_id, data); break;
	case news_popup: take_popup(window, process_id, data); break;
	case news_menu: take_menu(window, process_id, data); break;
	case news_focus:
		if (uint64_t guest = 0; reader.take(guest))
			focus_guest(window, guest);
		break;
	case news_focus_holder: set_focus(window); break;
	case news_cursor: take_guest_cursor(process_id, data); break;
	case news_capture:
		if (uint64_t guest = 0; reader.take(guest))
			guest_capture = guests.contains(guest) ? guest : 0;
		break;
	case news_holder: {
		uint64_t holder = 0;
		DesktopRect place;
		uint32_t shown = 0;
		if (reader.take(holder) && reader.take(place) && reader.take(shown))
			place_stand_in(holder, place, shown != 0);
		break;
	}
	case news_event: take_guest_event(window, data); break;
	case news_text: take_guest_text(process_id, data); break;
	case news_typed:
		if (std::array<uint32_t, 3> key{}; reader.take(key))
			type_key(key[0], key[1], key[2]);
		break;
	case news_place: {
		DesktopRect outer;
		uint64_t after = 0;
		uint32_t flags = 0;
		if (reader.take(outer) && reader.take(after) && reader.take(flags)) {
			const auto *parent = std::as_const(objects).window(std::as_const(objects).window(window)->parent);
			place_window(window, parent ? moved(outer, parent->x, parent->y) : outer, after, flags);
		}
		break;
	}
	case news_show:
		if (uint32_t command = 0; reader.take(command))
			show_window(window, command);
		break;
	case news_ended:
		ended_guests.insert(window);
		queue_changed(owner(window), 0x8);
		break;
	default: break;
	}
}

// Moves, sizes or shows a window of another process, which does it when it reads its messages: this process waits for that a moment, as
// Windows does. The place is relative to the window's parent. False when there is no such window.
bool NativeWindows::place_foreign(uint64_t handle, const DesktopRect &outer, uint64_t after, uint32_t flags)
{
	if (own_window(handle) || !foreign_window_size(handle))
		return false;
	std::vector<uint8_t> data;
	pack(data, outer);
	pack(data, after);
	pack(data, flags);
	tell_guest(handle, news_place, data);
	send_foreign(handle, guest_message, news_enter, 0, std::chrono::seconds(1));
	return true;
}

bool NativeWindows::show_foreign(uint64_t handle, uint32_t command)
{
	if (own_window(handle) || !foreign_window_size(handle))
		return false;
	std::vector<uint8_t> data;
	pack(data, command);
	tell_guest(handle, news_show, data);
	send_foreign(handle, guest_message, news_enter, 0, std::chrono::seconds(1));
	return true;
}

// SetParent of a window of another process: that process puts it into its new parent, a window of this one as a rule.
uint64_t NativeWindows::adopt_foreign(uint64_t handle, uint64_t parent)
{
	return send_foreign(handle, guest_message, news_adopt, parent, std::chrono::seconds(5)).value_or(0);
}

// Where a guest of this process's windows is on the screen.
std::optional<DesktopRect> NativeWindows::guest_place(uint64_t handle) const
{
	const auto guest = guests.find(handle);
	if (guest == guests.end())
		return std::nullopt;
	const auto *holder = std::as_const(objects).window(guest->second.holder);
	return guest->second.popup || !holder ? guest->second.place : moved(guest->second.place, holder->x, holder->y);
}

// The holder's client area moved or changed its size: the guests go with it, and are painted anew on a surface of the new size.
void NativeWindows::place_stand_in(uint64_t handle, const DesktopRect &place, bool shown)
{
	auto *window = objects.window(handle);
	if (!window || !window->stand_in || empty(place))
		return;
	const bool resized = place.right - place.left != window->width || place.bottom - place.top != window->height, appeared = shown && !window->visible;
	shift_window(handle, place.left - window->x, place.top - window->y);
	window = objects.window(handle);
	window->visible = shown;
	if (resized) {
		release_surface(handle);
		window = objects.window(handle);
		window->width = place.right - place.left;
		window->height = place.bottom - place.top;
		window->outer = place;
		window->bitmap = window->dc = 0;
	}
	objects.update_window_dcs(handle);
	tell_text_place();
	if (resized || appeared)
		for (const auto child : objects.child_windows(handle))
			expose(child, place, 0);
	drawing(handle);
}

// What changed since the last look is told to the other side, and what ended with its process is let go: called whenever a thread looks
// at its messages, and cheap while no window is another process's guest.
void NativeWindows::tend_guests()
{
	if (holders.empty() && guest_drawings.empty() && ended_guests.empty())
		return;
	const auto now = std::chrono::steady_clock::now();
	const bool look = now - guests_checked >= std::chrono::milliseconds(500);
	if (look)
		guests_checked = now;
	tend_holders(look);
	for (auto entry = guest_drawings.begin(); entry != guest_drawings.end();) {
		auto &drawing = entry->second;
		const auto holder = entry->first.first;
		const auto process_id = entry->first.second;
		const auto *window = std::as_const(objects).window(holder);
		const auto guest = std::find_if(guests.begin(), guests.end(),
			[&](const auto &item) { return item.second.holder == holder && item.second.process == process_id && !item.second.menu; });
		bool ended = false;
		if (look && guest != guests.end()) {
			// A guest tells its place before its process has written the window's record, so only a record that was there is one that went.
			const bool recorded = foreign_window_owner(guest->first).has_value();
			ended = !recorded && (guest->second.recorded || (::kill(pid_t(process_id), 0) != 0 && errno == ESRCH));
			guest->second.recorded |= recorded;
		}
		if (!window || ended) {
			drop_guests(holder, process_id);
			withdraw_drawing(holder, process_id);
			entry = guest_drawings.erase(entry);
			continue;
		}
		const auto place = client_of(*window);
		const bool shown = objects.window_visible(holder);
		if (guest != guests.end() && (drawing.told != place || drawing.shown != shown)) {
			std::vector<uint8_t> data;
			pack(data, holder);
			pack(data, place);
			pack(data, uint32_t(shown));
			// One that cannot be told yet, as its record is not written, is told at a later look.
			if (tell_guest(guest->first, news_holder, data)) {
				drawing.told = place;
				drawing.shown = shown;
			}
		}
		++entry;
	}
}

void NativeWindows::drop_guests(uint64_t holder, uint32_t process_id)
{
	drop_guest_menus(holder, process_id);
	for (auto entry = guests.begin(); entry != guests.end();) {
		const auto [handle, guest] = *entry;
		if (guest.holder != holder || (process_id && guest.process != process_id)) {
			++entry;
			continue;
		}
		forget_guest(handle);
		entry = guests.erase(entry);
		if (guest.popup && presentation.remove)
			presentation.remove(handle);
		else if (const auto *window = own_window(holder); window && !guest.popup)
			expose(holder, moved(guest.place, window->x, window->y), 0);
	}
}

// Windows destroys the children of a window that goes, whichever process they are of.
void NativeWindows::end_guests(uint64_t holder)
{
	for (const auto &[handle, guest] : guests)
		if (guest.holder == holder && !guest.popup)
			tell_guest(handle, news_ended, {});
	drop_guests(holder, 0);
}

void NativeWindows::tend_holders(bool look)
{
	std::vector<uint64_t> gone;
	for (auto &[handle, holder] : holders) {
		const bool ended = look && !foreign_window_owner(handle);
		bool held = false;
		for (const auto other : objects.window_handles()) {
			const auto *window = std::as_const(objects).window(other);
			if (window->parent != handle && window->owner != handle)
				continue;
			held = true;
			if (ended && window->parent == handle)
				ended_guests.insert(other);
		}
		if (held)
			tell_places(handle, holder);
		else
			gone.push_back(handle);
	}
	// The holder hands on the whole pointer while a guest has captured it.
	const auto captured = capture ? guest_of(capture) : 0;
	if (captured != told_capture) {
		const auto holder = captured ? holder_of(captured) : capture_holder;
		std::vector<uint8_t> data;
		pack(data, captured);
		tell_guest(holder, news_capture, data);
		told_capture = captured;
		capture_holder = holder;
	}
	for (const auto handle : gone) {
		tell_places(handle, holders[handle]);
		drop_stand_in(handle);
	}
	std::erase_if(ended_guests, [&](uint64_t handle) {
		const auto *window = std::as_const(objects).window(handle);
		return !window || window->destroying;
	});
}

bool NativeWindows::guests_ended() const
{
	const auto me = environment.thread_id();
	return std::any_of(ended_guests.begin(), ended_guests.end(), [&](uint64_t handle) {
		const auto *window = std::as_const(objects).window(handle);
		return window && !window->destroying && (!window->thread || window->thread == me);
	});
}

void NativeWindows::destroy_ended_guests()
{
	const auto me = environment.thread_id();
	for (const auto handle : std::set<uint64_t>(ended_guests)) {
		const auto *window = std::as_const(objects).window(handle);
		if (window && !window->destroying && window->thread && window->thread != me)
			continue;
		ended_guests.erase(handle);
		if (!window || window->destroying)
			continue;
		// One that a hook keeps, or that is being destroyed around this call, stays as it is.
		try { destroy(handle); } catch (uint32_t) {}
	}
}

// The guest a window of this process belongs to: the window right inside the holder's, or a popup the holder shows; 0 for any other.
uint64_t NativeWindows::guest_of(uint64_t handle) const
{
	while (const auto *window = std::as_const(objects).window(handle)) {
		if (!window->parent)
			return lent_popups.contains(handle) ? handle : 0;
		if (holders.contains(window->parent))
			return handle;
		handle = window->parent;
	}
	return 0;
}

uint64_t NativeWindows::holder_of(uint64_t guest) const
{
	if (const auto popup = lent_popups.find(guest); popup != lent_popups.end())
		return popup->second.holder;
	const auto *window = std::as_const(objects).window(guest);
	return window ? window->parent : 0;
}

void NativeWindows::send_guest_event(uint64_t guest, const DesktopEvent &event)
{
	const auto found = guests.find(guest);
	const bool menu = found != guests.end() && found->second.menu;
	std::vector<uint8_t> data;
	PackedEvent packed{event.wparam, event.lparam, uint32_t(event.kind), event.message, uint32_t(event.held_keys.size()),
		uint32_t(event.keymap.size()), event.x, event.y, menu ? uint64_t(uint32_t(guest)) : 0};
	const TextComposition text = event.composition ? *event.composition : TextComposition{};
	packed.committed = uint32_t(text.committed.size());
	packed.preedit = uint32_t(text.preedit.size());
	packed.cursor_begin = text.cursor_begin;
	packed.cursor_end = text.cursor_end;
	pack(data, packed);
	for (const auto key : event.held_keys)
		pack(data, key);
	for (const auto *part : {&event.keymap, &text.committed, &text.preedit})
		data.insert(data.end(), part->begin(), part->end());
	tell_guest(menu ? found->second.menu : guest, news_event, data);
}

// An event of the holder's host window arrives in the guest's process as one of its own: positions are those in the holder's client
// area, or in the popup.
void NativeWindows::take_guest_event(uint64_t guest, const std::vector<uint8_t> &data)
{
	Unpacker reader{data};
	PackedEvent packed;
	if (!reader.take(packed) || packed.kind > uint32_t(DesktopEventKind::moved) ||
		reader.left() < size_t(packed.held) * 4 + packed.keymap + packed.committed + packed.preedit)
		return;
	DesktopEvent event{objects.window_root(guest), packed.message, packed.wparam, packed.lparam, DesktopEventKind(packed.kind), packed.x, packed.y};
	event.held_keys.resize(packed.held);
	for (auto &key : event.held_keys)
		reader.take(key);
	const auto text = [&](uint32_t length) {
		const auto from = data.begin() + ptrdiff_t(reader.at);
		reader.at += length;
		return std::string(from, from + ptrdiff_t(length));
	};
	event.keymap = text(packed.keymap);
	if (event.kind == DesktopEventKind::composition) {
		auto committed = text(packed.committed), preedit = text(packed.preedit);
		event.composition = std::make_shared<TextComposition>(TextComposition{std::move(committed), std::move(preedit), packed.cursor_begin,
			packed.cursor_end});
	}
	if (event.kind == DesktopEventKind::keyboard_focus)
		event.window = event.lparam ? event.window : 0;
	else if (event.kind == DesktopEventKind::key || event.kind == DesktopEventKind::modifiers || event.kind == DesktopEventKind::keymap ||
		event.kind == DesktopEventKind::composition)
		event.window = 0;
	else if (packed.menu) {
		// The menu may have closed since.
		if (!lent_menus.contains(packed.menu))
			return;
		event.window = packed.menu;
	} else
		pointer_holder = holder_of(guest);
	note_arrival(event);
	publish_async_keys();
	pending_events.push_back(event);
	queue_changed(input_thread(event), 0x8);
}

// The keyboard came to a guest of this process: its window that asked for it keeps it, and the keys held already are known.
bool NativeWindows::guest_keyboard(const DesktopEvent &event)
{
	const auto *window = event.window ? std::as_const(objects).window(event.window) : nullptr;
	if (event.kind != DesktopEventKind::keyboard_focus || !window || !window->stand_in)
		return false;
	focus_leaving = false;
	key_down = {};
	for (const auto key : event.held_keys)
		if (key < key_down.size())
			key_down[key] = true;
	key_translation.reset();
	if (!focus && std::as_const(objects).window(event.lparam))
		set_focus(event.lparam);
	return true;
}

// A window of this process took or lost the keyboard: the holder, which has it from the host, hands it on.
void NativeWindows::tell_focus(uint64_t handle)
{
	if (!own_window(handle)) {
		tell_guest(handle, news_focus_holder, {});
		return;
	}
	const auto guest = guest_of(handle);
	if (!guest)
		return;
	std::vector<uint8_t> data;
	pack(data, guest);
	tell_guest(holder_of(guest), news_focus, data);
}

void NativeWindows::focus_guest(uint64_t holder, uint64_t guest)
{
	trace_focus("the keyboard is asked for by the guest", guest);
	if (guest_focus == guest || !own_window(holder))
		return;
	const auto root = objects.window_root(holder);
	// The program may focus a window of its own as it is activated; the guest asked last, so it has the keyboard in the end.
	if (active && active != root)
		activate(root);
	if (focus)
		set_focus(0);
	guest_focus = guest;
	guest_focus_root = root;
	if (guest_focus == guest && active == root)
		give_guest_keyboard();
	tell_text_place(true);
}

void NativeWindows::tell_guest_text(uint64_t holder, const std::optional<TextPlace> &place, bool restart)
{
	std::vector<uint8_t> data;
	pack(data, uint32_t(place.has_value()));
	pack(data, uint32_t(restart));
	pack(data, place ? place->area : std::array<int32_t, 4>{});
	tell_guest(holder, news_text, data);
}

void NativeWindows::take_guest_text(uint32_t process_id, const std::vector<uint8_t> &data)
{
	Unpacker reader{data};
	uint32_t takes = 0, restart = 0;
	GuestText text{process_id, {}};
	if (!reader.take(takes) || !reader.take(restart) || !reader.take(text.area))
		return;
	// It may come before the keyboard is the guest's, which then finds it here.
	if (takes)
		guest_text = text;
	else if (guest_text && guest_text->process == process_id)
		guest_text.reset();
	if (guest_focus)
		tell_text_place(restart != 0);
}

std::optional<TextPlace> NativeWindows::guest_text_place() const
{
	const auto guest = guests.find(guest_focus);
	const auto *root = guest_focus ? own_window(guest_focus_root) : nullptr;
	if (!root || guest == guests.end() || !guest_text || guest_text->process != guest->second.process)
		return std::nullopt;
	const auto &area = guest_text->area;
	return TextPlace{guest_focus_root, {area[0] - root->outer.left, area[1] - root->outer.top, area[2] - root->outer.left, area[3] - root->outer.top}};
}

void NativeWindows::give_guest_keyboard()
{
	if (!host_keymap.empty()) {
		DesktopEvent layout{0, 0, 0, 0, DesktopEventKind::keymap};
		layout.keymap = host_keymap;
		send_guest_event(guest_focus, layout);
	}
	if (host_modifiers)
		send_guest_event(guest_focus, *host_modifiers);
	DesktopEvent enter{0, 0, 0, guest_focus, DesktopEventKind::keyboard_focus};
	for (uint32_t key = 0; key < key_down.size(); ++key)
		if (key_down[key])
			enter.held_keys.push_back(key);
	send_guest_event(guest_focus, enter);
}

void NativeWindows::type_guest_key(uint32_t vk, uint32_t scan, uint32_t flags)
{
	std::vector<uint8_t> data;
	pack(data, std::array<uint32_t, 3>{vk, scan, flags});
	tell_guest(guest_focus, news_typed, data);
}

void NativeWindows::leave_guest_keyboard()
{
	if (guest_focus)
		send_guest_event(guest_focus, {0, 0, 0, 0, DesktopEventKind::keyboard_focus});
}

// The keyboard's events, while a guest has it; true when the guest alone gets this one.
bool NativeWindows::guest_key(const DesktopEvent &event)
{
	const auto menu = open_guest_menu(), taker = menu ? menu : guest_focus;
	switch (event.kind) {
	case DesktopEventKind::keymap:
		host_keymap = event.keymap;
		if (taker)
			send_guest_event(taker, event);
		return false;
	case DesktopEventKind::modifiers:
		host_modifiers = event;
		if (taker)
			send_guest_event(taker, event);
		return false;
	case DesktopEventKind::key:
		if (taker && event.message < key_down.size()) {
			key_down[event.message] = event.wparam != 0;
			send_guest_event(taker, event);
		}
		return taker != 0;
	case DesktopEventKind::composition:
		if (guest_focus && !menu)
			send_guest_event(guest_focus, event);
		return taker != 0;
	case DesktopEventKind::keyboard_focus:
		// A menu takes the keyboard from the host window under it for as long as it is open.
		if (menu && (!event.window || guests.contains(event.window)))
			return true;
		if (!guest_focus)
			return false;
		if (event.window != guest_focus_root) {
			// The host took the keyboard away: the guest gets it back with the window, unless the program then focuses another.
			leave_guest_keyboard();
			return false;
		}
		key_down = {};
		for (const auto key : event.held_keys)
			if (key < key_down.size())
				key_down[key] = true;
		activate(event.window);
		if (guest_focus)
			give_guest_keyboard();
		return true;
	default:
		return false;
	}
}

// The pointer over a guest, or pressed or captured by one, is the guest's; true when the event went there.
bool NativeWindows::guest_event(const DesktopEvent &event)
{
	// A menu its process closed already may still count as open here: what was posted is heard first, so that the press or the key
	// goes where it belongs by now.
	if (open_guest_menu() && (event.kind == DesktopEventKind::pointer_button || event.kind == DesktopEventKind::key))
		import_foreign_posts();
	if (guest_key(event))
		return true;
	const auto menu = open_guest_menu();
	const auto on = guests.find(event.window);
	const bool in_menu = on != guests.end() && on->second.menu;
	// The host closed the menu, or a press outside it does, which is spent with that.
	if (menu && ((event.kind == DesktopEventKind::popup_done && in_menu) || (event.kind == DesktopEventKind::pointer_button && event.wparam && !in_menu))) {
		send_guest_event(menu, {menu, 0, 0, 0, DesktopEventKind::popup_done});
		return true;
	}
	const bool leaves = event.kind == DesktopEventKind::pointer_leave;
	if (guests.empty() || (!leaves && event.kind != DesktopEventKind::pointer_motion && event.kind != DesktopEventKind::pointer_button &&
		event.kind != DesktopEventKind::pointer_wheel))
		return false;
	const auto popup = on;
	const auto *source = std::as_const(objects).window(event.window);
	if (!leaves && popup == guests.end() && !source)
		return false;
	const int32_t x = event.x + (popup != guests.end() ? popup->second.place.left : source ? source->outer.left : 0);
	const int32_t y = event.y + (popup != guests.end() ? popup->second.place.top : source ? source->outer.top : 0);
	uint64_t target = leaves ? 0 : in_menu ? event.window : guest_pressed ? guest_pressed : guest_capture;
	if (!target && !leaves && popup != guests.end())
		target = event.window;
	else if (!target && !leaves && !capture)
		target = guest_at(event.window, x, y);
	if (guest_pointer && guest_pointer != target) {
		send_guest_event(guest_pointer, {0, 0, 0, 0, DesktopEventKind::pointer_leave});
		guest_pointer = 0;
		if (!target)
			show_cursor();
	}
	const auto found = guests.find(target);
	if (found == guests.end())
		return false;
	if (guest_pointer != target) {
		track_pointer(0);
		guest_pointer = target;
	}
	pointer_away = false;
	cursor_x = x;
	cursor_y = y;
	if (event.kind == DesktopEventKind::pointer_button) {
		const uint32_t bit = 1U << ((event.message - 0x110U) & 7U);
		guest_buttons = event.wparam ? guest_buttons | bit : guest_buttons & ~bit;
		guest_pressed = guest_buttons ? target : 0;
	}
	const auto *holder = std::as_const(objects).window(found->second.holder);
	auto handed = event;
	handed.x = x - (found->second.popup ? found->second.place.left : holder->x);
	handed.y = y - (found->second.popup ? found->second.place.top : holder->y);
	send_guest_event(target, handed);
	return true;
}

// The guest at a point of the screen in a host window, when no window of this process lies over it there.
uint64_t NativeWindows::guest_at(uint64_t root, int32_t x, int32_t y)
{
	for (const auto &[handle, guest] : guests) {
		const auto *holder = own_window(guest.holder);
		if (guest.popup || !holder || objects.window_root(guest.holder) != root || !objects.window_visible(guest.holder))
			continue;
		const auto place = common(moved(guest.place, holder->x, holder->y), client_of(*holder));
		if (x < place.left || y < place.top || x >= place.right || y >= place.bottom)
			continue;
		const auto wanted = handle, outer = guest.holder;
		return pointer_child(root, x, y) == outer && guests.contains(wanted) ? wanted : 0;
	}
	return 0;
}

// The pointer over a guest has the shape its process chose, which the holder's host window shows.
void NativeWindows::tell_cursor(uint32_t shape, const CursorPicture *picture)
{
	if (!pointer_holder || !holders.contains(pointer_holder))
		return;
	std::vector<uint8_t> data;
	pack(data, shape);
	if (picture && !picture->frames.empty()) {
		const auto &frame = picture->frames.front();
		pack(data, std::array<uint32_t, 4>{frame.width, frame.height, frame.hotspot_x, frame.hotspot_y});
		data.insert(data.end(), frame.pixels.begin(), frame.pixels.end());
	}
	if (data == told_cursor)
		return;
	tell_guest(pointer_holder, news_cursor, data);
	told_cursor = std::move(data);
}

void NativeWindows::take_guest_cursor(uint32_t process_id, const std::vector<uint8_t> &data)
{
	const auto guest = guests.find(guest_pointer);
	Unpacker reader{data};
	uint32_t shape = 0;
	if (guest == guests.end() || guest->second.process != process_id || !presentation.cursor || !reader.take(shape))
		return;
	std::shared_ptr<CursorPicture> picture;
	if (std::array<uint32_t, 4> size{}; reader.take(size) && size[0] <= 1024 && size[1] <= 1024 && reader.left() == size_t(size[0]) * size[1] * 4) {
		picture = std::make_shared<CursorPicture>();
		picture->frames.push_back({size[0], size[1], size[2], size[3], {data.begin() + ptrdiff_t(reader.at), data.end()}, 0});
	}
	presentation.cursor(shape, std::move(picture));
}

}
