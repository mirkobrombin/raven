#pragma once

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace raven {

struct KeyboardKey {
	uint32_t code,scan,character;
	bool extended;
};

// A keyboard layout as Windows knows it: its handle, whose low word is the language, its identifier and the character set of the language.
struct KeyboardLayout {
	uint32_t handle=0x04090409,id=0x00000409;
	uint8_t charset=0;
};

// The Windows layout for one of the X keyboard database, by its name there; US English for a name that is not known.
KeyboardLayout windows_keyboard_layout(std::string_view name);

class KeyboardMap {
public:
	KeyboardMap();
	~KeyboardMap();
	void load(std::string_view text);
	void modifiers(uint32_t depressed,uint32_t latched,uint32_t locked,uint32_t group);
	KeyboardKey decode(uint32_t code) const;
	uint32_t mouse_modifiers() const;
	// Whether the shift (0x10), control (0x11) or alt (0x12) modifier is held in the current keymap state.
	bool modifier_active(uint32_t virtual_key) const;
	// The layouts of the keymap, never none, and the one in use.
	const std::vector<KeyboardLayout> &layouts() const { return known_layouts; }
	const KeyboardLayout &layout() const { return known_layouts[current]; }
private:
	std::vector<KeyboardLayout> known_layouts{KeyboardLayout{}};
	size_t current=0;
	struct State;
	std::unique_ptr<State> state;
};

}
