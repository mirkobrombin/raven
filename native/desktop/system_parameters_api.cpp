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
