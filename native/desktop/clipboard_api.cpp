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
	if (clipboard_opened && opened_here(clipboard.look(), thread))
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

void NativeWindows::register_clipboard_api(ApiRegistry &registry)
{
	// RavenClipboardOpen(window, ours): the public OpenClipboard, which also tells whether the owner is a window of this process.
	registry.add("RavenClipboardOpen", 2, [this](ApiCall &call) {
		const uint64_t window = call[0];
		if (window && !reachable(window)) {
			call.fail(error_invalid_window);
			return;
		}
		import_host_selection();
		bool taken = false, ours = false;
		clipboard.with([&](ClipboardState &state) {
			if (state.open && state.open_window != window)
				return false;
			taken = state.open = true;
			state.open_window = window;
			state.open_process = this_process();
			state.open_thread = environment.thread_id();
			ours = state.owner && state.owner_process == this_process();
			return true;
		});
		if (!taken) {
			call.fail(error_access_denied);
			return;
		}
		clipboard_opened = true;
		call.store<uint32_t>(call[1], ours);
		call.ret(1);
	});
	registry.add("CloseClipboard", 0, [this](ApiCall &call) {
		if (!opened_here(clipboard.look(), environment.thread_id())) {
			call.fail(error_clipboard_not_open);
			return;
		}
		close_clipboard();
		call.ret(1);
	});
	registry.add("RavenClipboardEmpty", 0, [this](ApiCall &call) {
		const auto before = clipboard.look();
		if (!opened_here(before, environment.thread_id())) {
			call.fail(error_clipboard_not_open);
			return;
		}
		if (before.owner && reachable(before.owner))
			send(before.owner, message_destroy_clipboard, 0, 0);
		clipboard.with([&](ClipboardState &state) {
			state.formats.clear();
			state.host_sum = 0;
			state.owner = state.open_window;
			// The desktop window belongs to no program, and so is never the asking one's.
			state.owner_process = !state.owner || state.owner == desktop_window() ? 0 : foreign_window_owner(state.owner).value_or(this_process());
			++state.sequence;
			return true;
		});
		call.ret(1);
	});
	// RavenClipboardPut(format, kind, bytes, size, from): what a program puts there, a promise to render it without bytes, or what was made of
	// another format.
	registry.add("RavenClipboardPut", 5, [this](ApiCall &call) {
		const uint32_t format = call.u32(0), kind = call.u32(1), from = call.u32(4);
		const auto bytes = call[2] ? call.read(call[2], call.u32(3)) : std::vector<uint8_t>{};
		uint32_t error = 0;
		uint64_t serial = 0;
		bool ours = false;
		clipboard.with([&](ClipboardState &state) {
			auto *entry = state.find(format);
			if (!state.open || !format || (from && !entry)) {
				error = error_clipboard_not_open;
				return false;
			}
			if (call[2] && !(serial = clipboard.keep(state, bytes))) {
				error = error_not_enough_memory;
				return false;
			}
			if (entry)
				*entry = {format, from, kind, serial};
			else
				state.formats.push_back({format, from, kind, serial});
			if (!from && !state.rendering)
				++state.sequence;
			ours = opened_here(state, environment.thread_id());
			return true;
		});
		if (error) {
			call.fail(error);
			return;
		}
		if (!ours)
			call.set_last_error(0);
		call.ret(serial ? serial : 1);
	});
	// RavenClipboardFind(format, what): what there is of a format, as seven words: where it is made from, its kind, its number in two halves,
	// its size and the owner in two halves.
	registry.add("RavenClipboardFind", 2, [this](ApiCall &call) {
		auto state = clipboard.look();
		if (!opened_here(state, environment.thread_id())) {
			call.fail(error_clipboard_not_open);
			return;
		}
		const auto *entry = state.find(call.u32(0));
		if (!entry) {
			call.fail(error_not_found);
			return;
		}
		const auto bytes = entry->serial ? clipboard.bytes(entry->serial) : std::nullopt;
		const std::array<uint32_t, 7> words{entry->from, entry->kind, uint32_t(entry->serial), uint32_t(entry->serial >> 32), bytes ? uint32_t(bytes->size()) : 0,
			uint32_t(state.owner), uint32_t(state.owner >> 32)};
		call.write(call[1], {reinterpret_cast<const uint8_t *>(words.data()), sizeof words});
		call.ret(1);
	});
	registry.add("RavenClipboardRead", 3, [this](ApiCall &call) {
		const auto bytes = clipboard.bytes(call.load<uint64_t>(call[0]));
		if (!bytes || bytes->size() > call.u32(2)) {
			call.fail(error_not_found);
			return;
		}
		call.write(call[1], *bytes);
		call.ret(1);
	});
	registry.add("RavenClipboardHold", 2, [this](ApiCall &call) {
		if (auto *const bitmap = objects.bitmap(call[0]))
			bitmap->held = call.u32(1) != 0;
		else if (auto *const palette = objects.palette(call[0]))
			palette->held = call.u32(1) != 0;
		call.ret(1);
	});
	registry.add("RavenClipboardRendering", 1, [this](ApiCall &call) {
		const bool begins = call.u32(0) != 0;
		clipboard.with([&](ClipboardState &state) { return state.rendering = begins ? this_process() : 0, true; });
		call.ret(1);
	});

	registry.add("IsClipboardFormatAvailable", 1, [this](ApiCall &call) {
		import_host_selection();
		call.ret(clipboard.look().find(call.u32(0)) != nullptr);
	});
	registry.add("CountClipboardFormats", 0, [this](ApiCall &call) {
		import_host_selection();
		call.ret(clipboard.look().formats.size());
	});
	registry.add("EnumClipboardFormats", 1, [this](ApiCall &call) {
		auto state = clipboard.look();
		if (!opened_here(state, environment.thread_id())) {
			call.fail(error_clipboard_not_open);
			return;
		}
		const auto *after = call.u32(0) ? state.find(call.u32(0)) : nullptr;
		const size_t next = !call.u32(0) ? 0 : after ? size_t(after - state.formats.data()) + 1 : state.formats.size();
		call.set_last_error(0);
		call.ret(next < state.formats.size() ? state.formats[next].format : 0);
	});
	// The first of a list of formats that the clipboard has: 0 when it is empty, -1 when it has none of them.
	registry.add("GetPriorityClipboardFormat", 2, [this](ApiCall &call) {
		import_host_selection();
		auto state = clipboard.look();
		if (state.formats.empty()) {
			call.ret(0);
			return;
		}
		const int count = call.i32(1);
		for (int index = 0; call[0] && index < count; ++index) {
			const auto format = call.load<uint32_t>(call[0] + uint64_t(index) * 4);
			if (state.find(format)) {
				call.ret(format);
				return;
			}
		}
		call.ret(uint32_t(-1));
	});
	registry.add("GetUpdatedClipboardFormats", 3, [this](ApiCall &call) {
		if (!call[2]) {
			call.fail(error_no_access);
			return;
		}
		import_host_selection();
		const auto formats = clipboard.look().formats;
		call.store<uint32_t>(call[2], uint32_t(formats.size()));
		if (formats.empty()) {
			call.ret(1);
			return;
		}
		if (call.u32(1) < formats.size() || !call[0]) {
			call.fail(call.u32(1) < formats.size() ? error_insufficient_buffer : error_no_access);
			return;
		}
		for (size_t index = 0; index < formats.size(); ++index)
			call.store<uint32_t>(call[0] + index * 4, formats[index].format);
		call.ret(1);
	});
	registry.add("GetClipboardOwner", 0, [this](ApiCall &call) { call.ret(clipboard.look().owner); });
	registry.add("GetClipboardViewer", 0, [this](ApiCall &call) { call.ret(clipboard.look().viewer); });
	registry.add("GetOpenClipboardWindow", 0, [this](ApiCall &call) { call.ret(clipboard.look().open_window); });
	registry.add("GetClipboardSequenceNumber", 0, [this](ApiCall &call) {
		import_host_selection();
		call.ret(clipboard.look().sequence);
	});
	// A listener gets WM_CLIPBOARDUPDATE once the clipboard closes after a change, and after what another client of the host's desktop
	// copied comes in.
	registry.add("AddClipboardFormatListener", 1, [this](ApiCall &call) {
		if (!reachable(call[0])) {
			call.fail(error_invalid_window);
			return;
		}
		bool added = false;
		clipboard.with([&](ClipboardState &state) {
			if ((added = std::find(state.listeners.begin(), state.listeners.end(), call[0]) == state.listeners.end()))
				state.listeners.push_back(call[0]);
			return added;
		});
		if (added)
			call.ret(1);
		else
			call.fail(error_invalid_parameter);
	});
	registry.add("RemoveClipboardFormatListener", 1, [this](ApiCall &call) {
		if (!reachable(call[0])) {
			call.fail(error_invalid_window);
			return;
		}
		bool removed = false;
		clipboard.with([&](ClipboardState &state) { return removed = std::erase(state.listeners, call[0]) != 0; });
		if (removed)
			call.ret(1);
		else
			call.fail(error_invalid_parameter);
	});
	// The viewers of the clipboard keep a chain among themselves: the system knows the first one, and each knows the next.
	registry.add("SetClipboardViewer", 1, [this](ApiCall &call) {
		if (call[0] && !reachable(call[0])) {
			call.fail(error_invalid_window);
			return;
		}
		uint64_t before = 0;
		clipboard.with([&](ClipboardState &state) {
			before = std::exchange(state.viewer, call[0]);
			return true;
		});
		if (call[0])
			draw_clipboard(call[0]);
		call.ret(before);
	});
	registry.add("ChangeClipboardChain", 2, [this](ApiCall &call) {
		if (!reachable(call[0]) || (call[1] && !reachable(call[1]))) {
			call.fail(error_invalid_window);
			return;
		}
		uint64_t viewer = 0;
		clipboard.with([&](ClipboardState &state) {
			if (state.viewer != call[0]) {
				viewer = state.viewer;
				return false;
			}
			state.viewer = call[1];
			return true;
		});
		call.ret(viewer && reachable(viewer) ? send(viewer, message_change_chain, call[0], call[1]) != 0 : 1);
	});
}

}
