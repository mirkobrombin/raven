#include "system_parameters.h"

#include <algorithm>
#include <cstring>

namespace raven {

namespace {

constexpr uint32_t text_type = 1, binary_type = 3, number_type = 4;
constexpr const char16_t *desktop = u"Desktop", *metrics = u"Desktop\\WindowMetrics", *mouse = u"Mouse", *keyboard = u"Keyboard", *cursors = u"Cursors",
	*access = u"Accessibility";
constexpr auto unkept = SettingForm::unkept, text = SettingForm::text, number = SettingForm::number;
constexpr auto clamp = SettingRange::clamp, truth = SettingRange::truth, refuse = SettingRange::refuse, quiet = SettingRange::refuse_quietly;

constexpr SystemSetting settings[] = {
	{0x01, 0x02, SettingForm::answer, u"Sound", u"Beep", 1, truth},
	{0x0a, 0x0b, text, keyboard, u"KeyboardSpeed", 31, clamp, 0, 31},
	{0x0e, 0x0f, text, desktop, u"ScreenSaveTimeOut", 900},
	{0x10, 0x11, text, desktop, u"ScreenSaveActive", 0, quiet, 0, 1},
	{0x16, 0x17, text, keyboard, u"KeyboardDelay", 1},
	{0x19, 0x1a, text, metrics, u"IconTitleWrap", 1, truth},
	{0x1b, 0x1c, unkept, desktop, u"MenuDropAlignment", 0, truth},
	{0, 0x1d, text, mouse, u"DoubleClickWidth", 4},
	{0, 0x1e, text, mouse, u"DoubleClickHeight", 4},
	{0, 0x20, text, mouse, u"DoubleClickSpeed", 500},
	{0, 0x21, text, mouse, u"SwapMouseButtons", 0, truth},
	{0x23, 0x24, unkept, desktop, u"FastTaskSwitch", 1, truth, 1},
	{0x26, 0x25, text, desktop, u"DragFullWindows", 1, truth},
	{0x38, 0x39, text, u"Accessibility\\ShowSounds", u"On", 0, truth},
	{0x44, 0x45, text, u"Accessibility\\Keyboard Preference", u"On", 0, truth},
	{0x46, 0x47, text, u"Accessibility\\Blind Access", u"On", 0, truth},
	{0x4a, 0x4b, SettingForm::smoothing, desktop, u"FontSmoothing", 1, truth},
	{0, 0x4c, text, desktop, u"DragWidth", 4},
	{0, 0x4d, text, desktop, u"DragHeight", 4},
	{0x5e, 0x5d, text, mouse, u"MouseTrails", 0},
	{0x5f, 0x60, text, mouse, u"SnapToDefaultButton", 0, truth},
	{0x62, 0x63, text, mouse, u"MouseHoverWidth", 4},
	{0x64, 0x65, text, mouse, u"MouseHoverHeight", 4},
	{0x66, 0x67, text, mouse, u"MouseHoverTime", 400, clamp, 10, INT32_MAX},
	{0x68, 0x69, text, desktop, u"WheelScrollLines", 3},
	{0x6a, 0x6b, text, desktop, u"MenuShowDelay", 400},
	{0x6c, 0x6d, text, desktop, u"WheelScrollChars", 3},
	{0x6e, 0x6f, text, u"Input Method", u"Show Status", 1, truth},
	{0x70, 0x71, text, mouse, u"MouseSensitivity", 10, quiet, 1, 20},
	{0x76, 0x77, text, desktop, u"ScreenSaverIsSecure", 0, truth},
	{0x8c, 0x8d, text, desktop, u"DragFromMaximize", 1, truth},
	{0x8e, 0x8f, text, desktop, u"SnapSizing", 1, truth},
	{0x90, 0x91, text, desktop, u"DockMoving", 1, truth},
	// What the system answers for and takes no change of.
	{0x4f, 0, unkept, desktop, u"LowPowerTimeout", 0},
	{0x50, 0, unkept, desktop, u"PowerOffTimeout", 0},
	{0x53, 0, unkept, desktop, u"LowPowerActive", 0},
	{0x54, 0, unkept, desktop, u"PowerOffActive", 0},
	{0x72, 0, unkept, desktop, u"ScreenSaverRunning", 0},
	{0x78, 0, unkept, desktop, u"WaitToKillTimeout", 5000},
	{0x7a, 0, unkept, desktop, u"WaitToKillServiceTimeout", 5000},
	{0x7e, 0, unkept, desktop, u"MouseDockThreshold", 64},
	{0x80, 0, unkept, desktop, u"PenDockThreshold", 72},
	{0x82, 0, unkept, desktop, u"WindowArranging", 1},
	{0x84, 0, unkept, desktop, u"MouseDragOutThreshold", 138},
	{0x86, 0, unkept, desktop, u"PenDragOutThreshold", 144},
	{0x88, 0, unkept, desktop, u"MouseSideMoveThreshold", 64},
	{0x8a, 0, unkept, desktop, u"PenSideMoveThreshold", 144},
	{0x2000, 0x2001, number, desktop, u"ForegroundLockTimeout", 200000},
	{0x2002, 0x2003, number, desktop, u"ActiveWndTrkTimeout", 0},
	{0x2004, 0x2005, number, desktop, u"ForegroundFlashCount", 7},
	{0x2006, 0x2007, number, desktop, u"CaretWidth", 1},
	{0x2008, 0x2009, number, desktop, u"ClickLockTime", 1200},
	{0x200a, 0x200b, number, desktop, u"FontSmoothingType", 2},
	{0x200c, 0x200d, number, desktop, u"FontSmoothingGamma", 1400},
	{0x200e, 0x200f, number, desktop, u"FocusBorderWidth", 1},
	{0x2010, 0x2011, number, desktop, u"FocusBorderHeight", 1},
	{0x2012, 0x2013, number, desktop, u"FontSmoothingOrientation", 1, refuse, 0, 1},
	{0x2014, 0x2015, number, access, u"MinimumHitRadius", 0},
	{0x2016, 0x2017, number, access, u"MessageDuration", 5, quiet, 5, 300},
	{0x2018, 0x2019, number, cursors, u"ContactVisualization", 1},
	{0x201a, 0x201b, number, cursors, u"GestureVisualization", 31},
	{0x201c, 0x201d, number, desktop, u"MouseWheelRouting", 2, refuse, 0, 2},
	{0x201e, 0x201f, number, cursors, u"PenVisualization", 35},
	{0x2020, 0x2021, unkept, desktop, u"PenArbitrationType", 3},
	{0x2022, 0x2023, number, desktop, u"CaretTimeout", 5000},
	{0x2024, 0x2025, unkept, desktop, u"Handedness", 0, truth},
	{0x2026, 0x2027, unkept, desktop, u"Setting2026", 0},
	{0x2028, 0x2029, number, cursors, u"CursorBaseSize", 32},
	{0x202a, 0x202b, unkept, desktop, u"Setting202a", 0},
	{0x202c, 0x202d, unkept, desktop, u"Setting202c", 0},
	{0x202e, 0x202f, unkept, desktop, u"Setting202e", 0},
};

constexpr SettingField filter_fields[] = {{4, u"Flags", 126}, {8, u"DelayBeforeAcceptance", 1000}, {12, u"AutoRepeatDelay", 1000}, {16, u"AutoRepeatRate", 500},
	{20, u"BounceTime", 0}};
constexpr SettingField toggle_fields[] = {{4, u"Flags", 62}}, sticky_fields[] = {{4, u"Flags", 510}}, timeout_fields[] = {{4, u"Flags", 2}, {8, u"TimeToWait", 300000}},
	mouse_fields[] = {{4, u"Flags", 62}, {8, u"MaximumSpeed", 80}, {12, u"TimeToMaximumSpeed", 3000}, {16, u"CtrlSpeed", 0}},
	sentry_fields[] = {{4, u"Flags", 2}, {8, u"FSTextEffect", 0}, {32, u"WindowsEffect", 1}},
	// Raven's windows are minimized without being drawn on their way.
	animation_fields[] = {{4, u"MinAnimate", 0}}, description_fields[] = {{4, u"On", 0}, {8, u"Locale", 0}};
constexpr SettingBlock blocks[] = {
	{0x32, 0x33, 24, 24, u"Accessibility\\Keyboard Response", filter_fields},
	{0x34, 0x35, 8, 8, u"Accessibility\\ToggleKeys", toggle_fields},
	{0x36, 0x37, 28, 28, u"Accessibility\\MouseKeys", mouse_fields},
	{0x3a, 0x3b, 8, 8, u"Accessibility\\StickyKeys", sticky_fields},
	{0x3c, 0x3d, 12, 12, u"Accessibility\\TimeOut", timeout_fields},
	{0x40, 0x41, 56, 48, u"Accessibility\\SoundSentry", sentry_fields},
	{0x48, 0x49, 8, 8, metrics, animation_fields, true},
	{0x74, 0x75, 12, 12, u"Accessibility\\AudioDescription", description_fields},
};

ControlPanelValue text_value(std::u16string_view path, std::u16string_view name, std::u16string_view content)
{
	return {std::u16string(path), std::u16string(name), text_type, registry_text(content)};
}

ControlPanelValue number_value(std::u16string_view path, std::u16string_view name, uint32_t content)
{
	ControlPanelValue value{std::u16string(path), std::u16string(name), number_type, std::vector<uint8_t>(4)};
	std::memcpy(value.data.data(), &content, 4);
	return value;
}

std::u16string digits(int64_t value)
{
	const auto narrow = std::to_string(value);
	return {narrow.begin(), narrow.end()};
}

// A LOGFONTW of the interface's face, nine points high and smoothed for the colours of the screen's dots.
std::vector<uint8_t> interface_face()
{
	std::vector<uint8_t> bytes(92);
	const int32_t height = -12, weight = 400;
	std::memcpy(bytes.data(), &height, 4);
	std::memcpy(bytes.data() + 16, &weight, 4);
	bytes[23] = 1;
	bytes[26] = 5;
	std::memcpy(bytes.data() + 28, u"Segoe UI", 16);
	return bytes;
}

std::vector<ControlPanelValue> make_defaults()
{
	std::vector<ControlPanelValue> values;
	for (const auto &setting : settings)
		if (setting.form == text)
			values.push_back(text_value(setting.path, setting.name, digits(setting.initial)));
		else if (setting.form == number)
			values.push_back(number_value(setting.path, setting.name, setting.initial));
		else if (setting.form == SettingForm::answer)
			values.push_back(text_value(setting.path, setting.name, setting.initial ? u"Yes" : u"No"));
		else if (setting.form == SettingForm::smoothing)
			values.push_back(text_value(setting.path, setting.name, setting.initial ? u"2" : u"0"));
	for (const auto &block : blocks)
		for (const auto &field : block.fields)
			if (std::u16string_view(field.name) != u"CtrlSpeed")
				values.push_back(text_value(block.path, field.name, digits(field.initial)));
	values.push_back(text_value(u"Accessibility\\HighContrast", u"Flags", u"126"));
	values.push_back(text_value(u"Accessibility\\HighContrast", u"High Contrast Scheme", u""));
	// A bit for each effect of the interface, the one an action beginning with 0x1000 names twice over.
	values.push_back({desktop, u"UserPreferencesMask", binary_type, {0xb0, 0x12, 0x05, 0x80, 0x10, 0x00, 0x00, 0x00}});
	for (const auto &[name, content] : {std::pair{u"WallPaper", u""}, {u"WallpaperStyle", u"10"}, {u"TileWallpaper", u"0"}, {u"Pattern", u""}, {u"CursorBlinkRate", u"530"},
			{u"CoolSwitchColumns", u"7"}, {u"CoolSwitchRows", u"3"}, {u"LeftOverlapChars", u"3"}, {u"RightOverlapChars", u"3"}, {u"WindowArrangementActive", u"1"},
			{u"BlockSendInputResets", u"0"}})
		values.push_back(text_value(desktop, name, content));
	values.push_back(number_value(desktop, u"LogPixels", 96));
	for (const auto &[name, content] : {std::pair{u"MouseSpeed", u"1"}, {u"MouseThreshold1", u"6"}, {u"MouseThreshold2", u"10"}, {u"Beep", u"No"}, {u"ExtendedSounds", u"No"}})
		values.push_back(text_value(mouse, name, content));
	values.push_back(text_value(keyboard, u"InitialKeyboardIndicators", u"2147483648"));
	values.push_back(text_value(u"Sound", u"ExtendedSounds", u"yes"));
	// Sizes are kept in twips, below zero, whatever the resolution.
	for (const auto &[name, content] : {std::pair{u"BorderWidth", u"-15"}, {u"PaddedBorderWidth", u"0"}, {u"CaptionWidth", u"-270"}, {u"CaptionHeight", u"-375"},
			{u"SmCaptionWidth", u"-255"}, {u"SmCaptionHeight", u"-255"}, {u"MenuWidth", u"-255"}, {u"MenuHeight", u"-270"}, {u"ScrollWidth", u"-255"},
			{u"ScrollHeight", u"-255"}, {u"IconSpacing", u"-1125"}, {u"IconVerticalSpacing", u"-1125"}, {u"MinWidth", u"-2310"}, {u"MinHorzGap", u"0"},
			{u"MinVertGap", u"0"}, {u"MinArrange", u"8"}, {u"Shell Icon Size", u"32"}})
		values.push_back(text_value(metrics, name, content));
	for (const auto *name : {u"CaptionFont", u"SmCaptionFont", u"MenuFont", u"StatusFont", u"MessageFont", u"IconFont"})
		values.push_back({metrics, name, binary_type, interface_face()});
	values.push_back(number_value(metrics, u"AppliedDPI", 96));
	for (const auto &[name, content] : {std::pair{u"ActiveBorder", u"180 180 180"}, {u"ActiveTitle", u"153 180 209"}, {u"AppWorkspace", u"171 171 171"},
			{u"Background", u"0 0 0"}, {u"ButtonAlternateFace", u"0 0 0"}, {u"ButtonDkShadow", u"105 105 105"}, {u"ButtonFace", u"240 240 240"},
			{u"ButtonHilight", u"255 255 255"}, {u"ButtonLight", u"227 227 227"}, {u"ButtonShadow", u"160 160 160"}, {u"ButtonText", u"0 0 0"},
			{u"GradientActiveTitle", u"185 209 234"}, {u"GradientInactiveTitle", u"215 228 242"}, {u"GrayText", u"109 109 109"}, {u"Hilight", u"0 120 215"},
			{u"HilightText", u"255 255 255"}, {u"HotTrackingColor", u"0 102 204"}, {u"InactiveBorder", u"244 247 252"}, {u"InactiveTitle", u"191 205 219"},
			{u"InactiveTitleText", u"0 0 0"}, {u"InfoText", u"0 0 0"}, {u"InfoWindow", u"255 255 225"}, {u"Menu", u"240 240 240"}, {u"MenuBar", u"240 240 240"},
			{u"MenuHilight", u"0 120 215"}, {u"MenuText", u"0 0 0"}, {u"Scrollbar", u"200 200 200"}, {u"TitleText", u"0 0 0"}, {u"Window", u"255 255 255"},
			{u"WindowFrame", u"100 100 100"}, {u"WindowText", u"0 0 0"}})
		values.push_back(text_value(u"Colors", name, content));
	return values;
}

bool same(std::u16string_view left, std::u16string_view right)
{
	const auto fold = [](char16_t character) { return character >= u'A' && character <= u'Z' ? char16_t(character + 32) : character; };
	return left.size() == right.size() && std::equal(left.begin(), left.end(), right.begin(), [&](char16_t a, char16_t b) { return fold(a) == fold(b); });
}

}

std::vector<uint8_t> registry_text(std::u16string_view content)
{
	std::vector<uint8_t> bytes((content.size() + 1) * 2);
	std::memcpy(bytes.data(), content.data(), content.size() * 2);
	return bytes;
}

std::u16string text_of(const ControlPanelValue &value)
{
	std::u16string content(value.data.size() / 2, u'\0');
	std::memcpy(content.data(), value.data.data(), content.size() * 2);
	return content.substr(0, content.find(u'\0'));
}

const std::vector<ControlPanelValue> &control_panel_defaults()
{
	static const auto values = make_defaults();
	return values;
}

const ControlPanelValue *control_panel_default(std::u16string_view path, std::u16string_view name)
{
	const auto &values = control_panel_defaults();
	const auto found = std::find_if(values.begin(), values.end(), [&](const ControlPanelValue &value) { return same(value.path, path) && same(value.name, name); });
	return found == values.end() ? nullptr : &*found;
}

const SystemSetting *setting_asked(uint32_t action)
{
	const auto found = std::find_if(std::begin(settings), std::end(settings), [action](const SystemSetting &setting) { return action && setting.get == action; });
	return found == std::end(settings) ? nullptr : found;
}

const SystemSetting *setting_changed(uint32_t action)
{
	const auto found = std::find_if(std::begin(settings), std::end(settings), [action](const SystemSetting &setting) { return action && setting.set == action; });
	return found == std::end(settings) ? nullptr : found;
}

const SettingBlock *setting_block(uint32_t action)
{
	const auto found = std::find_if(std::begin(blocks), std::end(blocks), [action](const SettingBlock &block) { return block.get == action || block.set == action; });
	return found == std::end(blocks) ? nullptr : found;
}

}
