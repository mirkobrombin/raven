#include "windows.h"

#include "cpu/native_cpu.h"
#include "nt/text.h"

#include <algorithm>
#include <utility>

namespace raven {

namespace {

constexpr uint32_t process_key = 0xe5;
// What imm32.dll answers a VK_PROCESSKEY with: this many messages at most.
constexpr uint32_t most_messages = 8;

uint32_t load32(std::span<const uint8_t> bytes, size_t offset)
{
	uint32_t value = 0;
	std::memcpy(&value, bytes.data() + offset, sizeof value);
	return value;
}

}

// Whether the window has an input context: one the program took it from (a game, a password box) gets keys alone.
bool NativeWindows::takes_composition(uint64_t window) const
{
	const auto *record = window ? std::as_const(objects).window(window) : nullptr;
	if (!record || record->destroying || text_input.disabled_threads.contains(UINT32_MAX) || text_input.disabled_threads.contains(record->thread))
		return false;
	const auto context = text_input.contexts.find(window);
	const uint64_t name = context == text_input.contexts.end() ? record->thread : context->second;
	return name && !text_input.closed.contains(name);
}

// Text goes where the program said it composes it, or else to its caret.
void NativeWindows::tell_text_place(bool restart)
{
	if (!presentation.text_input)
		return;
	std::optional<TextPlace> place = guest_text_place();
	const auto guest = focus ? guest_of(focus) : 0;
	if (takes_composition(focus) && objects.window_visible(focus)) {
		const auto *window = std::as_const(objects).window(focus);
		const auto root_handle = objects.window_root(focus);
		const auto *root = std::as_const(objects).window(root_handle);
		std::array<int32_t, 4> area{0, 0, 1, std::max(window->height, 1)};
		if (const auto chosen = text_input.places.find(focus); chosen != text_input.places.end())
			area = chosen->second;
		else if (caret && caret->window == focus)
			area = {caret->x, caret->y, caret->x + caret->width, caret->y + caret->height};
		if (root) {
			// The process that holds a guest shares the screen with it, not its windows.
			const auto x = window->x - (guest ? 0 : root->outer.left), y = window->y - (guest ? 0 : root->outer.top);
			place = TextPlace{root_handle, {area[0] + x, area[1] + y, area[2] + x, area[3] + y}};
		}
	}
	if (place == text_input.told && !restart)
		return;
	text_input.told = place;
	trace_focus(place ? "text goes to" : "no text for", place ? place->window : focus);
	if (const auto holder = guest ? holder_of(guest) : text_input.holder) {
		tell_guest_text(holder, guest ? place : std::nullopt, restart);
		text_input.holder = guest ? holder : 0;
	}
	presentation.text_input(guest ? std::nullopt : place, restart);
}

void NativeWindows::receive_composition(const DesktopEvent &event)
{
	if (!event.composition || !takes_composition(focus) || messages.size() >= 9000)
		return;
	const auto committed = from_utf8(event.composition->committed);
	// Without the guest's imm32.dll the settled text still arrives, as characters.
	if (!text_input.translate) {
		for (const auto unit : committed.substr(0, 1000))
			queue({focus, unit, 1, 0x102, message_time(), cursor_x, cursor_y});
		return;
	}
	Composed composed{focus, ++text_input.number, committed, from_utf8(event.composition->preedit)};
	const auto units = [&](int32_t bytes) {
		const auto &text = event.composition->preedit;
		return bytes < 0 || size_t(bytes) > text.size() ? -1 : int32_t(from_utf8(std::string_view(text).substr(0, size_t(bytes))).size());
	};
	composed.cursor_begin = units(event.composition->cursor_begin);
	composed.cursor_end = units(event.composition->cursor_end);
	text_input.composing = composed.preedit.empty() ? 0 : focus;
	const auto number = composed.number;
	text_input.waiting.push_back(std::move(composed));
	queue({focus, process_key, 1, 0x100, message_time(), cursor_x, cursor_y, number}, 1);
}

void NativeWindows::translate_composition(const Message &key)
{
	// What came before for the window and was never translated is lost, as the program let its message go.
	std::erase_if(text_input.waiting, [&](const Composed &item) { return item.window == key.window && item.number < key.character; });
	const auto found = std::find_if(text_input.waiting.begin(), text_input.waiting.end(), [&](const Composed &item) {
		return item.window == key.window && item.number == key.character;
	});
	if (found == text_input.waiting.end() || !text_input.translate)
		return;
	const auto composed = std::move(*found);
	text_input.waiting.erase(found);
	// The lengths of the two texts, the cursor and the texts, then room for the messages the guest makes of them.
	const bool narrow = process.mode() == NativeMode::x86;
	const size_t width = narrow ? 12 : 24;
	const size_t text = 16 + (composed.committed.size() + composed.preedit.size()) * 2, output = (text + 15) & ~size_t(15);
	std::vector<uint8_t> bytes(output + width * most_messages);
	const uint32_t header[]{uint32_t(composed.committed.size()), uint32_t(composed.preedit.size()), uint32_t(composed.cursor_begin),
		uint32_t(composed.cursor_end)};
	std::memcpy(bytes.data(), header, sizeof header);
	std::memcpy(bytes.data() + 16, composed.committed.data(), composed.committed.size() * 2);
	std::memcpy(bytes.data() + 16 + composed.committed.size() * 2, composed.preedit.data(), composed.preedit.size() * 2);
	const auto at = scratch_allocate(bytes.size());
	process.write_memory(at, bytes);
	const uint64_t arguments[]{key.window, at, at + output, most_messages};
	const auto called = invoke(text_input.translate, arguments);
	if (called.stop != NativeStop::returned)
		throw called;
	const auto count = std::min(uint32_t(called.value), most_messages);
	const auto made = process.read_memory(at + output, width * most_messages);
	const auto me = environment.thread_id();
	if (count)
		queue_changed(me, 0x108);
	// They are retrieved before input still waiting in the queue, as the characters of a key are.
	for (uint32_t index = 0; index < count; ++index) {
		const auto item = std::span<const uint8_t>(made).subspan(index * width, width);
		uint64_t wparam = load32(item, narrow ? 4 : 8), lparam = load32(item, narrow ? 8 : 16);
		if (!narrow) {
			wparam |= uint64_t(load32(item, 12)) << 32;
			lparam |= uint64_t(load32(item, 20)) << 32;
		}
		messages.insert(messages.begin() + index, Message{key.window, wparam, lparam, load32(item, 0), key.time, key.x, key.y, 0, me});
	}
}

void NativeWindows::move_input_context(uint64_t previous, uint64_t next)
{
	if (const auto composing = std::exchange(text_input.composing, 0); composing && text_input.translate && std::as_const(objects).window(composing)) {
		// The guest settles the text it still has: an update whose length of composed text is one it cannot have says so.
		text_input.waiting.push_back({composing, ++text_input.number, {}, {}, -2, -2});
		queue({composing, process_key, 1, 0x100, message_time(), cursor_x, cursor_y, text_input.number}, 1);
	}
	tell_text_place(true);
	if (!text_input.fallback || !presentation.text_input)
		return;
	constexpr uint64_t show_all = 0xc000000f;
	if (previous && takes_composition(previous))
		notify(previous, 0x281, 0, show_all);
	if (next && focus == next && takes_composition(next))
		notify(next, 0x281, 1, show_all);
}

void NativeWindows::forget_input_context(uint64_t window)
{
	text_input.contexts.erase(window);
	text_input.places.erase(window);
	if (text_input.composing == window)
		text_input.composing = 0;
	std::erase_if(text_input.waiting, [&](const Composed &item) { return item.window == window; });
}

// ravenhost.dll's private calls for imm32.dll, which lives in raven-user32.dll (input_method.c).
void NativeWindows::register_composition_api(ApiRegistry &registry)
{
	// RavenInputMethodOpen(translate, fallback) answers whether the host has input methods.
	registry.add("RavenInputMethodOpen", 2, [this](ApiCall &call) {
		text_input.translate = call[0];
		text_input.fallback = call[1];
		call.ret(presentation.text_input ? 1 : 0);
	});
	// RavenInputContext(window, action, value): the context of a window, -1 for the default one of its thread. Action 0 asks for it, 1 sets
	// it and 2 gives the default one back; 3 turns input methods off for the thread whose id is the value, -1 for all; 4 closes and 5 opens
	// the context that is the value, the id of its thread for a default one.
	registry.add("RavenInputContext", 3, [this](ApiCall &call) {
		if (const auto action = call.u32(1); action >= 3) {
			if (action == 3)
				text_input.disabled_threads.insert(call.u32(2) ? call.u32(2) : environment.thread_id());
			else if (action == 4)
				text_input.closed.insert(call[2]);
			else
				text_input.closed.erase(call[2]);
			tell_text_place(true);
			call.ret(1);
			return;
		}
		const auto *window = std::as_const(objects).window(call[0]);
		if (!window) {
			call.fail(1400);
			return;
		}
		const auto found = text_input.contexts.find(call[0]);
		const bool disabled = text_input.disabled_threads.contains(UINT32_MAX) || text_input.disabled_threads.contains(window->thread);
		const uint64_t before = disabled ? 0 : found == text_input.contexts.end() ? UINT64_MAX : found->second;
		if (call.u32(1) == 1)
			text_input.contexts[call[0]] = call[2];
		else if (call.u32(1) == 2)
			text_input.contexts.erase(call[0]);
		if (call.u32(1) && call[0] == focus)
			tell_text_place(true);
		call.ret(before);
	});
	// RavenInputPlace(window, rectangle): where the program composes, or no rectangle for its caret.
	registry.add("RavenInputPlace", 2, [this](ApiCall &call) {
		if (!std::as_const(objects).window(call[0])) {
			call.fail(1400);
			return;
		}
		if (call[1])
			text_input.places[call[0]] = call.load<std::array<int32_t, 4>>(call[1]);
		else
			text_input.places.erase(call[0]);
		if (call[0] == focus)
			tell_text_place();
		call.ret(1);
	});
	// RavenInputRestart(): the host's input method forgets what it is composing.
	registry.add("RavenInputRestart", 0, [this](ApiCall &call) {
		text_input.composing = 0;
		tell_text_place(true);
		call.ret(1);
	});
}

}
