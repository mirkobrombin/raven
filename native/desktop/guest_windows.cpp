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
