#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace raven {

// What SystemParametersInfo asks for and changes, and where under HKEY_CURRENT_USER\Control Panel each value is kept for the user.

struct ControlPanelValue {
	std::u16string path, name;
	uint32_t type = 0;
	std::vector<uint8_t> data;
};

// Every value the key holds in a new profile.
const std::vector<ControlPanelValue> &control_panel_defaults();
const ControlPanelValue *control_panel_default(std::u16string_view path, std::u16string_view name);

// The key as the registry of the prefix keeps it; the paths start below Control Panel.
struct ControlPanel {
	std::function<std::optional<ControlPanelValue>(const std::u16string &path, const std::u16string &name)> read;
	std::function<void(const ControlPanelValue &value)> write;
};

std::vector<uint8_t> registry_text(std::u16string_view text);
std::u16string text_of(const ControlPanelValue &value);

// How a number is written: not at all, as text, as a DWORD, as "Yes" or "No", or as the "2" or "0" of the smoothing of fonts.
enum class SettingForm : uint8_t { unkept, text, number, answer, smoothing };
// What becomes of a number out of range: it is brought into it, it counts as true, or the call fails, with or without an error.
enum class SettingRange : uint8_t { clamp, truth, refuse, refuse_quietly };

struct SystemSetting {
	uint16_t get, set;
	SettingForm form;
	const char16_t *path, *name;
	uint32_t initial;
	SettingRange range = SettingRange::clamp;
	uint32_t least = 0, most = UINT32_MAX;
};

// The setting an action asks for or changes; null for the actions with a structure or a meaning of their own. The numbers from 0x2000 on,
// and the speed of the mouse, are given in place of the pointer, the others as the parameter.
const SystemSetting *setting_asked(uint32_t action);
const SystemSetting *setting_changed(uint32_t action);

// The accessibility structures: their size first, then numbers that are kept as text.
struct SettingField {
	uint32_t place;
	const char16_t *name;
	uint32_t initial;
};
struct SettingBlock {
	uint16_t get, set;
	uint32_t size, narrow_size;
	const char16_t *path;
	std::span<const SettingField> fields;
	// Whether the size must be named in the call as well.
	bool told = false;
};
const SettingBlock *setting_block(uint32_t action);

}
