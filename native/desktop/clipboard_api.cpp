#include "clipboard_host.h"
#include "clipboard_store.h"
#include "foreign_surface.h"
#include "nt/api.h"
#include "nt/text.h"
#include "windows.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

#include <unistd.h>

// The clipboard as the programs of a prefix share it: who has it open, whom it belongs to, the formats on it and the windows that hear of
// its changes. The guest's user32 keeps the handles, and makes the formats that Windows makes from others.

namespace raven {

namespace {

constexpr uint32_t error_access_denied = 5, error_no_access = 998, error_invalid_parameter = 87, error_insufficient_buffer = 122;
constexpr uint32_t error_not_found = 1168, error_invalid_window = 1400, error_clipboard_not_open = 1418, error_not_enough_memory = 8;
constexpr uint32_t message_render_all = 0x306, message_destroy_clipboard = 0x307, message_draw_clipboard = 0x308;
constexpr uint32_t message_change_chain = 0x30d, message_clipboard_update = 0x31d;
constexpr uint32_t format_text = 1, format_bitmap = 2, format_picture = 3, format_oem_text = 7, format_dib = 8, format_unicode_text = 13;
constexpr uint32_t format_enhanced = 14, format_locale = 16, format_dib5 = 17;

// What Windows makes of what, in the order in which it lists the formats it adds: the first source that is there serves.
struct MadeFormat {
	uint32_t format;
	std::array<uint32_t, 2> from;
};
constexpr MadeFormat made_formats[] = {{format_text, {format_unicode_text, format_oem_text}}, {format_oem_text, {format_unicode_text, format_text}},
	{format_unicode_text, {format_text, format_oem_text}}, {format_picture, {format_enhanced, 0}}, {format_enhanced, {format_picture, 0}},
	{format_bitmap, {format_dib, format_dib5}}, {format_dib, {format_bitmap, format_dib5}}, {format_dib5, {format_bitmap, format_dib}}};

uint32_t this_process()
{
	return uint32_t(::getpid());
}

bool opened_here(const ClipboardState &state, uint32_t thread)
{
	return state.open && state.open_process == this_process() && state.open_thread == thread;
}

}

bool NativeWindows::reachable(uint64_t window) const
{
	return std::as_const(objects).window(window) || foreign_window_owner(window);
}

// WM_DRAWCLIPBOARD does not wait for the viewer's answer.
void NativeWindows::draw_clipboard(uint64_t viewer)
{
	notify(viewer, message_draw_clipboard, clipboard.look().owner, 0);
}

// The viewer and the listeners hear of what changed since they last did.
void NativeWindows::tell_clipboard_change()
{
	uint64_t viewer = 0;
	std::vector<uint64_t> listeners;
	clipboard.with([&](ClipboardState &state) {
		if (state.told == state.sequence)
			return false;
		state.told = state.sequence;
		std::erase_if(state.listeners, [&](uint64_t window) { return !reachable(window); });
		viewer = state.viewer;
		listeners = state.listeners;
		return true;
	});
	if (viewer && reachable(viewer))
		draw_clipboard(viewer);
	for (const auto window : listeners)
		if (reachable(window))
			post(window, message_clipboard_update, 0, 0);
}
