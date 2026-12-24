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
	std::optional<TextPlace> place;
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
			const auto x = window->x - root->outer.left, y = window->y - root->outer.top;
			place = TextPlace{root_handle, {area[0] + x, area[1] + y, area[2] + x, area[3] + y}};
		}
	}
	if (place == text_input.told && !restart)
		return;
	text_input.told = place;
	presentation.text_input(place, restart);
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
