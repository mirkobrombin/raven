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

// Closing adds the formats that Windows can make of those that are there, and offers all of them to the host's desktop.
void NativeWindows::close_clipboard()
{
	std::vector<std::string> offered;
	clipboard.with([&](ClipboardState &state) {
		const auto add = [&](uint32_t format, uint32_t from, uint64_t serial) {
			state.formats.push_back({format, from, 0, serial});
			++state.sequence;
		};
		const auto root = [&](uint32_t format) {
			const auto *entry = format ? state.find(format) : nullptr;
			return entry && !entry->from;
		};
		const bool text = state.find(format_text) || state.find(format_oem_text) || state.find(format_unicode_text);
		if (text && !state.find(format_locale)) {
			// The language of the keyboard layout, which is the American one.
			const uint32_t language = 0x409;
			if (const auto serial = clipboard.keep(state, {reinterpret_cast<const uint8_t *>(&language), sizeof language}))
				add(format_locale, 0, serial);
		}
		for (const auto &made : made_formats) {
			if (state.find(made.format))
				continue;
			for (const auto from : made.from)
				if (root(from)) {
					add(made.format, from, 0);
					break;
				}
		}
		state.open = false;
		state.open_window = 0;
		if (state.told != state.sequence && state.formats.size())
			offered = host_forms(state);
		return true;
	});
	if (!offered.empty() && presentation.selection_publish)
		presentation.selection_publish(offered);
	tell_clipboard_change();
}

// A thread that ends closes the clipboard it left open.
void NativeWindows::clipboard_thread_ended(uint32_t thread)
{
	if (opened_here(clipboard.look(), thread))
		close_clipboard();
}

// The owner goes: it may still render what it promised, and what it does not is gone with it.
void NativeWindows::release_clipboard(uint64_t window)
{
	const auto before = clipboard.look();
	if (before.owner == window && before.owner) {
		if (std::any_of(before.formats.begin(), before.formats.end(), [](const auto &entry) { return !entry.from && !entry.serial; }))
			send(window, message_render_all, 0, 0);
		clipboard.with([&](ClipboardState &state) {
			if (state.owner != window)
				return false;
			const size_t count = state.formats.size();
			state.drop_promises();
			state.owner = 0;
			state.owner_process = 0;
			if (state.formats.size() != count)
				++state.sequence;
			return true;
		});
		tell_clipboard_change();
	}
}

// What stays of a destroyed window: neither the viewer nor a listener, and what it had open is closed.
void NativeWindows::forget_clipboard_window(uint64_t window)
{
	const auto state = clipboard.look();
	if (state.open && state.open_window == window)
		close_clipboard();
	clipboard.with([&](ClipboardState &now) {
		const bool viewing = now.viewer == window;
		if (viewing)
			now.viewer = 0;
		return std::erase(now.listeners, window) != 0 || viewing;
	});
}

// A selection that another client of the host's desktop made replaces the clipboard, once for all the processes that see it.
void NativeWindows::import_host_selection()
{
	if (!presentation.selection_offer || !presentation.selection_fetch)
		return;
	const auto offer = presentation.selection_offer();
	if (!offer || offer->counter == host_selection || clipboard.look().open)
		return;
	host_selection = offer->counter;
	if (offer->forms.contains(raven_form()))
		return;
	const auto taken = from_host_forms(presentation.selection_fetch(wanted_forms(offer->forms)), clipboard_paths);
	if (taken.formats.empty())
		return;
	bool changed = false;
	clipboard.with([&](ClipboardState &state) {
		if (state.open || state.host_sum == taken.sum)
			return false;
		state.formats.clear();
		for (const auto &[format, bytes] : taken.formats)
			if (const auto serial = clipboard.keep(state, bytes))
				state.formats.push_back({format, 0, 0, serial});
		state.host_sum = taken.sum;
		state.owner = 0;
		state.owner_process = 0;
		++state.sequence;
		changed = true;
		return true;
	});
	if (changed)
		close_clipboard();
}

// Another client of the host's desktop wants the clipboard in one of the forms it was offered in: an owner that promised it renders it
// now, as for a program that asks.
void NativeWindows::answer_host_selection(uint64_t request, const std::string &form)
{
	std::string answer;
	for (const auto format : formats_of_host_form(form)) {
		auto state = clipboard.look();
		const auto *entry = state.find(format);
		if (!entry || entry->from)
			continue;
		if (!entry->serial && state.owner && reachable(state.owner)) {
			clipboard.with([](ClipboardState &now) { return now.rendering = this_process(), true; });
			try {
				send(state.owner, 0x305, format, 0);
			} catch (const uint32_t &) {
				// An owner that is gone renders nothing.
			}
			clipboard.with([](ClipboardState &now) { return now.rendering = 0, true; });
			state = clipboard.look();
			entry = state.find(format);
		}
		const auto bytes = entry && entry->serial ? clipboard.bytes(entry->serial) : std::nullopt;
		if (bytes && !(answer = to_host_form(form, format, *bytes, clipboard_paths)).empty())
			break;
	}
	if (presentation.selection_answer)
		presentation.selection_answer(request, answer);
}
