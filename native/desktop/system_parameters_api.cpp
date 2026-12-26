#include "windows.h"

#include "nt/text.h"
#include "system_parameters.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <sys/mman.h>

namespace raven {

namespace {

constexpr uint32_t text_type = 1, binary_type = 3, number_type = 4;
constexpr const char16_t *desktop_place = u"Desktop", *metrics_place = u"Desktop\\WindowMetrics", *mouse_place = u"Mouse", *contrast_place = u"Accessibility\\HighContrast";
constexpr uint32_t error_parameter = 87, error_no_access = 998, error_unknown_setting = 1439;
constexpr uint32_t keep_for_user = 1, tell_windows = 2;
// The fields of NONCLIENTMETRICS in their order; the last is missing in the structure of older programs.
constexpr const char16_t *frame_names[] = {u"BorderWidth", u"ScrollWidth", u"ScrollHeight", u"CaptionWidth", u"CaptionHeight", u"CaptionFont", u"SmCaptionWidth",
	u"SmCaptionHeight", u"SmCaptionFont", u"MenuWidth", u"MenuHeight", u"MenuFont", u"StatusFont", u"MessageFont", u"PaddedBorderWidth"};
constexpr const char16_t *icon_names[] = {u"IconSpacing", u"IconVerticalSpacing", u"IconTitleWrap", u"IconFont"};
constexpr const char16_t *minimized_names[] = {u"MinWidth", u"MinHorzGap", u"MinVertGap", u"MinArrange"};

bool is_font(std::u16string_view name) { return name.ends_with(u"Font"); }
// These are counts, the rest of the sizes are lengths in twips.
bool is_plain(std::u16string_view name) { return name == u"IconTitleWrap" || name == u"MinArrange"; }

std::u16string digits(int64_t value)
{
	const auto narrow = std::to_string(value);
	return {narrow.begin(), narrow.end()};
}

int64_t number_in(std::u16string_view text)
{
	const auto narrow = to_utf8(std::u16string(text));
	int64_t value = 0;
	std::from_chars(narrow.data(), narrow.data() + narrow.size(), value);
	return value;
}

}

ControlPanelValue NativeWindows::panel_value(const std::u16string &path, const std::u16string &name) const
{
	if (const auto found = panel_unsaved.find(path + u'\\' + name); found != panel_unsaved.end())
		return found->second;
	if (control_panel.read)
		if (auto kept = control_panel.read(path, name))
			return *kept;
	const auto *usual = control_panel_default(path, name);
	return usual ? *usual : ControlPanelValue{path, name, 0, {}};
}

// A change is the user's when the caller says so, and otherwise lasts as long as the program.
void NativeWindows::set_panel_value(ControlPanelValue value, bool keep)
{
	const auto place = value.path + u'\\' + value.name;
	if (keep && control_panel.write) {
		control_panel.write(value);
		panel_unsaved.erase(place);
	} else {
		panel_unsaved[place] = std::move(value);
	}
}

uint32_t NativeWindows::panel_number(const SystemSetting &setting) const
{
	const auto value = panel_value(setting.path, setting.name);
	switch (setting.form) {
	case SettingForm::answer: {
		const auto text = text_of(value);
		return !text.empty() && (text[0] == u'Y' || text[0] == u'y' || text[0] == u'1');
	}
	case SettingForm::smoothing: return number_in(text_of(value)) != 0;
	case SettingForm::text: return uint32_t(number_in(text_of(value)));
	default: break;
	}
	uint32_t number = setting.initial;
	if (value.type == number_type && value.data.size() >= 4)
		std::memcpy(&number, value.data.data(), 4);
	return number;
}

int32_t NativeWindows::panel_length(const std::u16string &name) const
{
	constexpr int64_t per_inch = 1440, resolution = 96;
	const auto value = number_in(text_of(panel_value(metrics_place, name)));
	return int32_t(value < 0 && !is_plain(name) ? (-value * resolution + per_inch / 2) / per_inch : value);
}

void NativeWindows::set_control_panel(ControlPanel panel)
{
	control_panel = std::move(panel);
	apply_panel();
}

// What the runtime itself goes by: the sizes of the frame's parts, the double click, the buttons and the caret.
void NativeWindows::apply_panel()
{
	const auto number = [&](uint32_t action) { return int32_t(panel_number(*setting_changed(action))); };
	auto metrics = objects.nonclient_metrics();
	// Neither a frame nor a bar has a size that hides the window; a value that no control panel offers is brought into reach.
	const auto length = [&](const char16_t *name, int32_t least) { return std::clamp(panel_length(name), least, 200); };
	metrics.frame_x = metrics.dialog_x + length(u"BorderWidth", 0) + length(u"PaddedBorderWidth", 0);
	metrics.frame_y = metrics.dialog_y + length(u"BorderWidth", 0) + length(u"PaddedBorderWidth", 0);
	metrics.button_x = length(u"CaptionWidth", 8);
	metrics.button_y = length(u"CaptionHeight", 8);
	metrics.caption = metrics.button_y + 1;
	metrics.small_button_x = length(u"SmCaptionWidth", 8);
	metrics.small_button_y = length(u"SmCaptionHeight", 8);
	metrics.small_caption = metrics.small_button_y + 1;
	metrics.menu_button = length(u"MenuWidth", 8);
	metrics.menu = length(u"MenuHeight", 8) + 1;
	metrics.scroll_width = length(u"ScrollWidth", 8);
	metrics.scroll_height = length(u"ScrollHeight", 8);
	metrics.icon_spacing_x = length(u"IconSpacing", 32);
	metrics.icon_spacing_y = length(u"IconVerticalSpacing", 32);
	metrics.arrange = panel_length(u"MinArrange");
	metrics.double_click_x = number(0x1d);
	metrics.double_click_y = number(0x1e);
	metrics.drag_x = number(0x4c);
	metrics.drag_y = number(0x4d);
	metrics.menus_to_the_left = number(0x1c) != 0;
	metrics.show_sounds = number(0x39) != 0;
	metrics.swapped_buttons = number(0x21) != 0;
	objects.set_nonclient_metrics(metrics);
	double_click_time = std::min(number(0x20) > 0 ? uint32_t(number(0x20)) : 500U, 5000U);
	if (system_table)
		set_system_table(system_table);
}

// WM_SETTINGCHANGE to every window, naming the part of the registry that changed when it is one of its own.
void NativeWindows::tell_setting(uint32_t action, std::u16string_view part)
{
	const auto name = scratch_allocate((part.size() + 1) * 2);
	process.write_memory(name, registry_text(part));
	send_to_all(0x1a, action, name, std::chrono::seconds(1));
}
