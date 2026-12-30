#include "windows.h"
#include "us_layout.h"
#include "nt/raven_input.h"

#include <algorithm>
#include <cstring>

namespace raven {

namespace {

// KEYBDINPUT and MOUSEINPUT flags.
constexpr uint32_t key_extended = 0x1, key_up = 0x2, key_unicode = 0x4, key_scancode = 0x8;
constexpr uint32_t mouse_move = 0x1, mouse_wheel = 0x800, mouse_hwheel = 0x1000, mouse_absolute = 0x8000, mouse_virtual_desk = 0x4000;

// The virtual key of an extended scan code: the keys of the cursor block and the Windows keys.
uint32_t extended_key(uint32_t scan)
{
	switch (scan) {
	case 0x1c: return 0x0d;
	case 0x1d: return 0xa3;
	case 0x35: return 0x6f;
	case 0x38: return 0xa5;
	case 0x47: return 0x24;
	case 0x48: return 0x26;
	case 0x49: return 0x21;
	case 0x4b: return 0x25;
	case 0x4d: return 0x27;
	case 0x4f: return 0x23;
	case 0x50: return 0x28;
	case 0x51: return 0x22;
	case 0x52: return 0x2d;
	case 0x53: return 0x2e;
	case 0x5b: return 0x5b;
	case 0x5c: return 0x5c;
	case 0x5d: return 0x5d;
	default: return 0;
	}
}

// The scan code of a virtual key, as MapVirtualKey gives it, and whether the key is an extended one whatever the caller says.
std::pair<uint32_t, bool> scan_of(uint32_t vk)
{
	switch (vk) {
	case 0xa0: return {0x2a, false};
	case 0xa1: return {0x36, false};
	case 0xa2: return {0x1d, false};
	case 0xa3: return {0x1d, true};
	case 0xa4: return {0x38, false};
	case 0xa5: return {0x38, true};
	case 0x5b: case 0x5c: case 0x5d: return {vk, true};
	default: break;
	}
	for (uint32_t scan = 1; scan < 89; ++scan)
		if (scan_to_vk[scan] == vk)
			return {scan, false};
	return {0, false};
}

}

// A key SendInput types: it goes down or up for GetAsyncKeyState at once, and reaches the focus window as the keyboard's would.
void NativeWindows::type_key(uint32_t vk, uint32_t scan, uint32_t flags)
{
	const bool pressed = !(flags & key_up);
	KeyboardKey key{};
	if (flags & key_unicode) {
		// The character itself, under VK_PACKET, which TranslateMessage turns into that character.
		key.code = 0xe7;
		key.character = scan;
	} else {
		uint32_t code = vk;
		if (flags & key_scancode) {
			key.scan = scan & 0xff;
			key.extended = (flags & key_extended) || (scan >> 8) == 0xe0;
			code = key.extended ? extended_key(key.scan) : key.scan < 89 ? scan_to_vk[key.scan] : 0;
		} else {
			const auto [found, extended] = scan_of(vk);
			key.scan = scan ? scan & 0xff : found;
			key.extended = (flags & key_extended) || extended;
		}
		// The messages name SHIFT, CONTROL and ALT whichever side was typed; the scan code and the extended bit tell the sides apart.
		if (code >= 0xa0 && code <= 0xa5) {
			if (code == 0xa1) key.scan = 0x36;
			code = 0x10 + (code - 0xa0) / 2;
		}
		if (!code || code > 0xff)
			return;
		key.code = code;
		const bool shift = vk_delivered[0x10] & 0x80, control = vk_delivered[0x11] & 0x80, caps = vk_delivered[0x14] & 1;
		const auto characters = key_characters(code);
		const bool letter = code >= 'A' && code <= 'Z';
		key.character = control && letter ? code - 'A' + 1 : (shift != (caps && letter)) ? characters.second : characters.first;
	}
	const bool previous = (vk_delivered[key.code] & 0x80) != 0;
	record_key(vk_async, key.code, (uint64_t(key.scan & 0xff) << 16) | (uint64_t(key.extended) << 24), pressed);
	if (pressed && (key.code == 0x14 || key.code == 0x90 || key.code == 0x91))
		vk_async[key.code] ^= 1;
	publish_async_keys();
	if (key.scan && key.scan < 0x80 && !(flags & key_unicode))
		direct_input_change(RAVEN_INPUT_KEY, key.scan | (key.extended ? 0x80U : 0), pressed ? 0x80 : 0);
	// An open menu takes the keys, wherever they come from.
	if (menu_active() && pressed)
		menu_typed(key);
	else if (!menu_active() && guest_focus)
		type_guest_key(vk, scan, flags);
	else if (!menu_active() && focus && std::as_const(objects).window(focus) && objects.window_visible(focus) && messages.size() < 10000)
		deliver_key(key, pressed, previous);
}

// The pointer SendInput moves or clicks: the event goes to the window under the cursor, or to the one holding the capture, as the
// compositor's would.
void NativeWindows::type_pointer(DesktopEventKind kind, uint32_t message, uint64_t wparam)
{
	pointer_away = false;
	uint64_t window = capture && std::as_const(objects).window(capture) ? objects.window_root(capture) : 0;
	if (!window) {
		const auto under = window_at(cursor_x, cursor_y);
		window = under ? objects.window_root(under) : 0;
	}
	const auto *record = window ? std::as_const(objects).window(window) : nullptr;
	if (!record || !record->visible) {
		if (kind != DesktopEventKind::pointer_button)
			return;
		window = 0;
	}
	DesktopEvent event{window, message, wparam, 0, kind};
	if (record && window) {
		event.x = cursor_x - record->outer.left;
		event.y = cursor_y - record->outer.top;
	}
	note_arrival(event);
	publish_async_keys();
	receive(event);
}

void NativeWindows::type_mouse(int32_t dx, int32_t dy, uint32_t data, uint32_t flags)
{
	if (flags & mouse_move) {
		const auto &screen = objects.nonclient_metrics();
		int64_t x = int64_t(cursor_x) + dx, y = int64_t(cursor_y) + dy;
		// An absolute position is in 65536ths of the primary screen, or of all of them.
		if (flags & mouse_absolute) {
			const auto whole = flags & mouse_virtual_desk ? screen.virtual_screen() : screen.monitor(0).area;
			x = whole.left + int64_t(dx) * (whole.right - whole.left) / 65536;
			y = whole.top + int64_t(dy) * (whole.bottom - whole.top) / 65536;
		}
		// The pointer stays on a monitor.
		const auto held = [](int64_t at) { return int32_t(std::clamp<int64_t>(at, INT32_MIN / 2, INT32_MAX / 2)); };
		const DesktopRect point{held(x), held(y), held(x), held(y)};
		const auto area = screen.monitor(screen.nearest_monitor(point)).area;
		cursor_x = std::clamp(point.left, area.left, area.right - 1);
		cursor_y = std::clamp(point.top, area.top, area.bottom - 1);
		type_pointer(DesktopEventKind::pointer_motion, 0, 0);
	}
	// The left, right and middle buttons, down and up, as the host's button codes.
	static constexpr struct { uint32_t flag, button; bool down; } buttons[] = {{0x2, 0x110, true}, {0x4, 0x110, false},
		{0x8, 0x111, true}, {0x10, 0x111, false}, {0x20, 0x112, true}, {0x40, 0x112, false}};
	for (const auto &button : buttons)
		if (flags & button.flag)
			type_pointer(DesktopEventKind::pointer_button, button.button, button.down);
	if (flags & mouse_wheel)
		type_pointer(DesktopEventKind::pointer_wheel, uint32_t(int32_t(int16_t(data))), 0);
	if (flags & mouse_hwheel)
		type_pointer(DesktopEventKind::pointer_wheel, uint32_t(int32_t(int16_t(data))), 1);
}

void NativeWindows::register_input_api(ApiRegistry &registry)
{
	// SendInput types the INPUT records in turn and answers how many it typed; a size that is not the caller's INPUT fails.
	registry.add("SendInput", 3, [this](ApiCall &call) {
		const bool wide = call.pointer_width() == 8;
		const uint32_t count = call.u32(0), size = wide ? 40 : 28, data = wide ? 8 : 4;
		if (call.u32(2) != size || count > 65536) {
			call.fail(87, 0);
			return;
		}
		try {
			const auto bytes = count ? call.read(call[1], size_t(count) * size) : std::vector<uint8_t>{};
			const auto word = [&](size_t at, size_t width) {
				uint32_t value = 0;
				std::memcpy(&value, bytes.data() + at, width);
				return value;
			};
			for (uint32_t index = 0; index < count; ++index) {
				const size_t at = size_t(index) * size;
				if (word(at, 4) == 0)
					type_mouse(int32_t(word(at + data, 4)), int32_t(word(at + data + 4, 4)), word(at + data + 8, 4), word(at + data + 12, 4));
				else if (word(at, 4) == 1)
					type_key(word(at + data, 2), word(at + data + 2, 2), word(at + data + 4, 4));
			}
			call.ret(count);
		} catch (const ApiFault &) {
			call.fail(998, 0);
		}
	});
}

}
