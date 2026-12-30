#include "cursor_picture.h"
#include "foreign_surface.h"
#include "windows.h"

#include <algorithm>
#include <array>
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

struct PackedEvent {
	uint64_t wparam = 0, lparam = 0;
	uint32_t kind = 0, message = 0, held = 0, keymap = 0;
	int32_t x = 0, y = 0;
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

void NativeWindows::tell_guest(uint64_t window, uint64_t news, const std::vector<uint8_t> &data)
{
	post_foreign_message(window, guest_message, news, uint64_t(::getpid()), data);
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
bool NativeWindows::lend_frame(uint64_t handle, std::shared_ptr<ForeignSurface> &surface, const DesktopBitmap &bitmap,
	std::span<const uint8_t> pixels, std::optional<DesktopRect> part)
{
	const DesktopRect whole{0, 0, int32_t(bitmap.width), int32_t(bitmap.height)};
	if (!surface || surface->width != bitmap.width || surface->height != bitmap.height) {
		surface = ForeignSurface::open_for_drawing(handle, bitmap.width, bitmap.height, uint32_t(::getpid()));
		part.reset();
	}
	if (!surface)
		return false;
	const auto area = part ? common(*part, whole) : whole;
	const size_t stride = size_t(bitmap.width) * 4;
	auto target = surface->pixels->data();
	for (int32_t row = area.top; row < area.bottom && area.left < area.right; ++row) {
		const size_t at = size_t(row) * stride + size_t(area.left) * 4;
		std::memcpy(target + at, pixels.data() + at, size_t(area.right - area.left) * 4);
	}
	surface->publish_frame();
	return true;
}
