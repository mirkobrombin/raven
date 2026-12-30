#include "windows.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

// The keyboard layout of the user's desktop as programs learn of it. The desktop chooses among its layouts, for every program at once.

namespace raven {

namespace {

constexpr uint32_t error_invalid_parameter = 87, input_language_change = 0x51;

// A layout's handle is a signed 32-bit number that fills the program's pointer.
uint64_t handle_of(const KeyboardLayout &layout)
{
	return uint64_t(int64_t(int32_t(layout.handle)));
}

}

uint64_t NativeWindows::keyboard_layout() const
{
	return handle_of(keyboard_map.layout());
}

// GetKeyboardLayout reads the layout after the colors of the system table.
void NativeWindows::publish_keyboard_layout()
{
	if (system_table)
		__atomic_store_n(reinterpret_cast<uint32_t *>(system_table + keyboard_layout_at), keyboard_map.layout().handle, __ATOMIC_RELEASE);
}

// The desktop took another layout: the window with the keyboard is told.
void NativeWindows::keyboard_layout_changed(uint32_t before)
{
	const auto &now = keyboard_map.layout();
	if (now.handle == before)
		return;
	publish_keyboard_layout();
	if (focus && std::as_const(objects).window(focus))
		post(focus, input_language_change, now.charset, handle_of(now));
}

void NativeWindows::register_keyboard_layouts(ApiRegistry &registry)
{
	registry.add("GetKeyboardLayout", 1, [this](ApiCall &call) { call.ret(keyboard_layout()); });
	// GetKeyboardLayoutList(count, layouts): how many the desktop has when no place for them is given, else how many were copied.
	registry.add("GetKeyboardLayoutList", 2, [this](ApiCall &call) {
		const auto &all = keyboard_map.layouts();
		if (call.i32(0) <= 0 || !call[1]) {
			call.ret(all.size());
			return;
		}
		const size_t count = std::min(all.size(), size_t(call.i32(0)));
		for (size_t index = 0; index < count; ++index)
			call.store_pointer(call[1] + index * call.pointer_width(), handle_of(all[index]));
		call.ret(count);
	});
	// The layout by its identifier: eight hexadecimal digits.
	const auto digits = [this] {
		std::string text(8, '0');
		uint32_t id = keyboard_map.layout().id;
		for (size_t at = 8; at-- > 0; id >>= 4)
			text[at] = "0123456789ABCDEF"[id & 15];
		return text;
	};
	registry.add("GetKeyboardLayoutNameW", 1, [digits](ApiCall &call) {
		const auto text = digits();
		call.put_wide(call[0], std::u16string(text.begin(), text.end()), 9);
		call.ret(1);
	});
	registry.add("GetKeyboardLayoutNameA", 1, [digits](ApiCall &call) {
		call.put_narrow(call[0], digits(), 9);
		call.ret(1);
	});
	// Activating a layout gives back the one it replaces. The desktop chooses the layout, so only the one in use can be activated, by its
	// handle or as the previous (0) or next (1) one when it is alone.
	registry.add("ActivateKeyboardLayout", 2, [this](ApiCall &call) {
		const uint32_t asked = call.u32(0);
		if (asked != keyboard_map.layout().handle && (asked > 1 || keyboard_map.layouts().size() > 1)) {
			call.fail(error_invalid_parameter);
			return;
		}
		call.ret(keyboard_layout());
	});
	// A name loads the layout it stands for when the desktop has it, and gives the one in use otherwise. None can be unloaded.
	const auto load = [this](std::string_view name) {
		const uint32_t id = uint32_t(std::strtoul(std::string(name).c_str(), nullptr, 16));
		for (const auto &layout : keyboard_map.layouts())
			if (layout.id == id)
				return handle_of(layout);
		return keyboard_layout();
	};
	registry.add("LoadKeyboardLayoutW", 2, [load](ApiCall &call) {
		std::string name;
		for (const auto character : call.wide(call[0], 9))
			name += char(character < 128 ? character : u' ');
		call.ret(load(name));
	});
	registry.add("LoadKeyboardLayoutA", 2, [load](ApiCall &call) { call.ret(load(call.narrow(call[0], 9))); });
	registry.add("LoadKeyboardLayoutEx", 3, [this](ApiCall &call) { call.ret(keyboard_layout()); });
	registry.add("UnloadKeyboardLayout", 1, [](ApiCall &call) { call.fail(error_invalid_parameter); });
}

}
