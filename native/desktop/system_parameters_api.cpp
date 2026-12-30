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

void NativeWindows::register_system_parameters(ApiRegistry &registry)
{
	const auto length_value = [](const char16_t *name, int32_t value) {
		return ControlPanelValue{metrics_place, name, text_type, registry_text(digits(is_plain(name) ? value : -int64_t(value) * 15))};
	};
	const auto font_of = [this](const char16_t *name) {
		auto bytes = panel_value(metrics_place, name).data;
		bytes.resize(92);
		return bytes;
	};
	// A LOGFONT of the caller's kind from the wide one, and back.
	const auto narrow_font = [](const std::vector<uint8_t> &wide) {
		std::vector<uint8_t> bytes(wide.begin(), wide.begin() + 28);
		bytes.resize(60);
		std::u16string face(32, u'\0');
		std::memcpy(face.data(), wide.data() + 28, 64);
		const auto text = to_ansi(face.substr(0, face.find(u'\0')), system_ansi_page());
		std::memcpy(bytes.data() + 28, text.data(), std::min<size_t>(text.size(), 31));
		return bytes;
	};
	const auto wide_font = [](const std::vector<uint8_t> &narrow) {
		std::vector<uint8_t> bytes(narrow.begin(), narrow.begin() + 28);
		bytes.resize(92);
		const std::string face(reinterpret_cast<const char *>(narrow.data() + 28), ::strnlen(reinterpret_cast<const char *>(narrow.data() + 28), 32));
		const auto text = from_ansi(face, system_ansi_page());
		std::memcpy(bytes.data() + 28, text.data(), std::min<size_t>(text.size(), 31) * 2);
		return bytes;
	};
	// A structure of sizes and fonts, whose own size comes first: `names` are its fields.
	const auto read_sizes = [=, this](ApiCall &call, uint64_t address, std::span<const char16_t *const> names, bool ansi, uint32_t dpi) {
		const auto scale = [dpi](int32_t value) { return int32_t((int64_t(value) * dpi + (value < 0 ? -48 : 48)) / 96); };
		uint64_t at = address + 4;
		for (const auto *name : names) {
			if (!is_font(name)) {
				const auto value = panel_length(name);
				call.store<int32_t>(at, is_plain(name) ? value : scale(value));
				at += 4;
				continue;
			}
			auto font = font_of(name);
			int32_t height = 0;
			std::memcpy(&height, font.data(), 4);
			height = scale(height);
			std::memcpy(font.data(), &height, 4);
			if (ansi)
				font = narrow_font(font);
			call.write(at, font);
			at += font.size();
		}
	};
	const auto write_sizes = [=, this](ApiCall &call, uint64_t address, std::span<const char16_t *const> names, bool ansi, uint32_t dpi, bool keep) {
		// What is kept is the size at 96 dots per inch.
		const auto plain = [dpi](int32_t value) { return int32_t((int64_t(value) * 96 + (value < 0 ? -int64_t(dpi) : dpi) / 2) / dpi); };
		uint64_t at = address + 4;
		for (const auto *name : names) {
			if (is_font(name)) {
				auto font = call.read(at, ansi ? 60 : 92);
				at += font.size();
				int32_t height = 0;
				std::memcpy(&height, font.data(), 4);
				height = plain(height);
				std::memcpy(font.data(), &height, 4);
				set_panel_value({metrics_place, name, binary_type, ansi ? wide_font(font) : font}, keep);
			} else {
				const auto value = call.load<int32_t>(at);
				set_panel_value(length_value(name, is_plain(name) ? value : plain(value)), keep);
				at += 4;
			}
		}
	};
	// The three structures of sizes: whether the action is about one, and what became of it.
	const auto sizes = [=](ApiCall &call, uint32_t action, uint64_t pointer, bool ansi, uint32_t dpi, bool keep) -> std::optional<bool> {
		std::span<const char16_t *const> names;
		if (action == 0x29 || action == 0x2a)
			names = frame_names;
		else if (action == 0x2b || action == 0x2c)
			names = minimized_names;
		else if (action == 0x2d || action == 0x2e)
			names = icon_names;
		else
			return std::nullopt;
		if (!pointer)
			return false;
		uint32_t whole = 4;
		for (const auto *name : names)
			whole += is_font(name) ? (ansi ? 60 : 92) : 4;
		const auto size = call.load<uint32_t>(pointer);
		if (names.data() == frame_names && size == whole - 4)
			names = names.first(names.size() - 1);
		else if (size != whole)
			return false;
		if (action & 1)
			read_sizes(call, pointer, names, ansi, dpi);
		else
			write_sizes(call, pointer, names, ansi, dpi, keep);
		return true;
	};
	const auto title_font = [=, this](ApiCall &call, uint64_t pointer, bool ansi, uint32_t dpi) {
		auto font = font_of(u"IconFont");
		int32_t height = 0;
		std::memcpy(&height, font.data(), 4);
		height = int32_t((int64_t(height) * dpi - 48) / 96);
		std::memcpy(font.data(), &height, 4);
		call.write(pointer, ansi ? narrow_font(font) : font);
	};
	// SystemParametersInfoForDpi(action, parameter, data, update, dpi) answers only what has fonts, scaled for the DPI it names.
	registry.add("SystemParametersInfoForDpi", 5, [=](ApiCall &call) {
		const uint32_t action = call.u32(0), dpi = call.u32(4);
		if (!call[2] || !dpi || (action != 0x1f && action != 0x29 && action != 0x2d)) {
			call.fail(error_parameter);
			return;
		}
		if (action == 0x1f)
			title_font(call, call[2], false, dpi);
		call.ret(action == 0x1f || sizes(call, action, call[2], false, dpi, false).value_or(false));
	});

	// The accessibility structures. One of the wrong size is refused without an error, as is one whose size the call names differently,
	// which is emptied.
	const auto block_call = [this](ApiCall &call, const SettingBlock &block, uint32_t action, uint32_t parameter, uint64_t pointer, bool keep) {
		const uint32_t size = call.pointer_width() == 4 ? block.narrow_size : block.size;
		if (!pointer || call.load<uint32_t>(pointer) != size)
			return false;
		if (action == block.get && parameter != size && (parameter || block.told)) {
			call.write(pointer + 4, std::vector<uint8_t>(size - 4));
			return false;
		}
		if (action == block.get)
			call.write(pointer + 4, std::vector<uint8_t>(size - 4));
		for (const auto &field : block.fields) {
			if (action == block.get)
				call.store<uint32_t>(pointer + field.place, uint32_t(number_in(text_of(panel_value(block.path, field.name)))));
			else
				set_panel_value({block.path, field.name, text_type, registry_text(digits(call.load<uint32_t>(pointer + field.place)))},
					keep && control_panel_default(block.path, field.name));
		}
		// The keys that move the pointer are in the mode of digits.
		constexpr uint32_t mouse_keys = 0x36, digits_mode = 0x10000000;
		if (action == mouse_keys)
			call.store<uint32_t>(pointer + 4, call.load<uint32_t>(pointer + 4) | digits_mode);
		return true;
	};
	// HIGHCONTRAST ends in a pointer to the name of a scheme, which is always there.
	const auto contrast = [this](ApiCall &call, bool ask, uint64_t pointer, bool ansi, bool keep) {
		const size_t width = call.pointer_width();
		if (!pointer || call.load<uint32_t>(pointer) != 8 + width)
			return false;
		if (ask) {
			constexpr size_t page = 4096;
			if (!high_contrast_scheme)
				high_contrast_scheme = process.map_memory(page, PROT_READ | PROT_WRITE);
			// The narrow name has the second half of the page.
			const auto scheme = text_of(panel_value(contrast_place, u"High Contrast Scheme"));
			call.put_wide(high_contrast_scheme, scheme, page / 4);
			call.put_narrow(high_contrast_scheme + page / 2, to_ansi(scheme, system_ansi_page()), page / 2);
			call.store<uint32_t>(pointer + 4, uint32_t(number_in(text_of(panel_value(contrast_place, u"Flags")))));
			call.store_pointer(pointer + 8, high_contrast_scheme + (ansi ? page / 2 : 0));
			return true;
		}
		set_panel_value({contrast_place, u"Flags", text_type, registry_text(digits(call.load<uint32_t>(pointer + 4)))}, keep);
		if (const auto name = call.load_pointer(pointer + 8))
			set_panel_value({contrast_place, u"High Contrast Scheme", text_type,
				registry_text(ansi ? from_ansi(call.narrow(name), system_ansi_page()) : call.wide(name))}, keep);
		return true;
	};
	// One of the effects of the interface: a bit of a mask, the lower of the two actions that name it asking for it.
	const auto effect = [](uint32_t action) { return std::pair<size_t, uint8_t>{(action - 0x1000) / 16, uint8_t(1U << ((action - 0x1000) / 2 % 8))}; };
	const auto effects = [this] {
		auto mask = panel_value(desktop_place, u"UserPreferencesMask").data;
		mask.resize(8);
		return mask;
	};

	const auto inform = [=, this](ApiCall &call, bool ansi) {
		const uint32_t action = call.u32(0), parameter = call.u32(1), how = call.u32(3);
		const uint64_t pointer = call[2];
		const bool keep = how & keep_for_user;
		// A change that was made: the windows are told when it is the user's too.
		const auto changed = [&](std::u16string_view part = {}) {
			apply_panel();
			if (keep && (how & tell_windows)) {
				tell_setting(action, part);
				call.set_last_error(0);
			}
			call.ret(1);
		};
		const auto text_setting = [&](const char16_t *path, const char16_t *name, int64_t value) {
			set_panel_value({path, name, text_type, registry_text(digits(value))}, keep);
		};
		const auto answer = [&](uint32_t value) {
			if (!pointer) {
				call.fail(error_no_access);
				return;
			}
			call.store<uint32_t>(pointer, value);
			call.ret(1);
		};
		if (call.pointer_width() == 4 && (action == 0x78 || action == 0x7a)) {
			call.fail(120);
			return;
		}
		if (const auto *setting = setting_asked(action)) {
			const auto value = panel_number(*setting);
			// Four steps of the keyboard's delay, whatever is written.
			answer(action == 0x16 ? value & 3 : value);
			return;
		}
		if (const auto *setting = setting_changed(action)) {
			uint32_t value = action >= 0x2000 || action == 0x71 ? uint32_t(pointer) : parameter;
			if (setting->range == SettingRange::truth)
				value = value != 0;
			else if (setting->range == SettingRange::clamp)
				value = std::clamp(value, setting->least, setting->most);
			else if (value < setting->least || value > setting->most) {
				if (setting->range == SettingRange::refuse)
					call.fail(error_parameter);
				else
					call.ret(0);
				return;
			}
			// The state of the input methods is told only when it changes.
			if (action == 0x6f && value == panel_number(*setting)) {
				call.ret(1);
				return;
			}
			ControlPanelValue stored{setting->path, setting->name, text_type, {}};
			switch (setting->form) {
			case SettingForm::answer: stored.data = registry_text(value ? u"Yes" : u"No"); break;
			case SettingForm::smoothing: stored.data = registry_text(value ? u"2" : u"0"); break;
			case SettingForm::text: stored.data = registry_text(digits(value)); break;
			default:
				stored.type = number_type;
				stored.data.resize(4);
				std::memcpy(stored.data.data(), &value, 4);
			}
			set_panel_value(std::move(stored), keep && setting->form != SettingForm::unkept);
			changed();
			return;
		}
		if (action >= 0x1000 && action < 0x1056) {
			const auto [place, bit] = effect(action);
			auto mask = effects();
			if (!(action & 1)) {
				answer((mask[place] & bit) != 0);
				return;
			}
			constexpr uint32_t without_effect = 0x1027;
			if (action != without_effect) {
				mask[place] = uint8_t(pointer ? mask[place] | bit : mask[place] & ~bit);
				set_panel_value({desktop_place, u"UserPreferencesMask", binary_type, mask}, keep);
			}
			changed();
			return;
		}
		if (const auto *block = setting_block(action)) {
			if (!block_call(call, *block, action, parameter, pointer, keep))
				call.ret(0);
			else if (action == block->set)
				changed(block->told ? u"WindowMetrics" : u"");
			else
				call.ret(1);
			return;
		}
		if (const auto done = sizes(call, action, pointer, ansi, objects.nonclient_metrics().dpi, keep)) {
			if (!*done)
				call.ret(0);
			else if (action & 1)
				call.ret(1);
			else
				changed(u"WindowMetrics");
			return;
		}
		switch (action) {
		case 0x03:
		case 0x04: {
			static constexpr const char16_t *names[] = {u"MouseThreshold1", u"MouseThreshold2", u"MouseSpeed"};
			if (!pointer) {
				call.fail(error_no_access);
				return;
			}
			for (uint32_t index = 0; index < 3; ++index)
				if (action == 0x03)
					call.store<int32_t>(pointer + index * 4, int32_t(number_in(text_of(panel_value(mouse_place, names[index])))));
				else
					text_setting(mouse_place, names[index], call.load<int32_t>(pointer + index * 4));
			if (action == 0x03)
				call.ret(1);
			else
				changed();
			return;
		}
		case 0x05: answer(uint32_t(panel_length(u"BorderWidth"))); return;
		case 0x06:
			if (int32_t(parameter) == panel_length(u"BorderWidth")) {
				call.ret(1);
				return;
			}
			set_panel_value(length_value(u"BorderWidth", int32_t(parameter)), keep);
			changed();
			return;
		// The spacing of icons: with a pointer the calls ask for it.
		case 0x0d:
		case 0x18: {
			const auto *name = action == 0x0d ? u"IconSpacing" : u"IconVerticalSpacing";
			if (pointer) {
				answer(uint32_t(panel_length(name)));
				return;
			}
			if (!parameter) {
				call.ret(1);
				return;
			}
			constexpr int32_t least = 32;
			set_panel_value(length_value(name, std::max(int32_t(parameter), least)), keep);
			changed();
			return;
		}
		case 0x12:
			if (pointer)
				call.store<uint32_t>(pointer, 0);
			call.fail(error_unknown_setting);
			return;
		case 0x14: {
			std::u16string path;
			if (pointer)
				path = ansi ? from_ansi(call.narrow(pointer), system_ansi_page()) : call.wide(pointer);
			set_panel_value({desktop_place, u"WallPaper", text_type, registry_text(path)}, keep);
			changed();
			return;
		}
		case 0x73: {
			if (!pointer || !parameter) {
				call.ret(0);
				return;
			}
			const auto path = text_of(panel_value(desktop_place, u"WallPaper"));
			if (ansi)
				call.put_narrow(pointer, to_ansi(path, system_ansi_page()), parameter);
			else
				call.put_wide(pointer, path, parameter);
			call.ret(1);
			return;
		}
		case 0x1f:
			if (!pointer) {
				call.fail(error_no_access);
				return;
			}
			title_font(call, pointer, ansi, objects.nonclient_metrics().dpi);
			call.ret(1);
			return;
		case 0x22: {
			if (!pointer) {
				call.ret(0);
				return;
			}
			const auto font = call.read(pointer, ansi ? 60 : 92);
			set_panel_value({metrics_place, u"IconFont", binary_type, ansi ? wide_font(font) : font}, keep);
			changed();
			return;
		}
		case 0x30: {
			if (!pointer) {
				call.fail(error_no_access);
				return;
			}
			const auto work = objects.nonclient_metrics().work_area();
			const int32_t rect[] = {work.left, work.top, work.right, work.bottom};
			call.write(pointer, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(rect), 16));
			call.ret(1);
			return;
		}
		// The work area is what the panels of the host's desktop leave, so another one is taken note of and given back by its owner.
		case 0x2f: {
			if (!pointer) {
				call.fail(error_no_access);
				return;
			}
			if (call.load<int32_t>(pointer) >= call.load<int32_t>(pointer + 8) || call.load<int32_t>(pointer + 4) >= call.load<int32_t>(pointer + 12)) {
				call.fail(error_parameter);
				return;
			}
			changed();
			return;
		}
		case 0x42:
		case 0x43:
			if (!contrast(call, action == 0x42, pointer, ansi, keep))
				call.ret(0);
			else if (action == 0x42)
				call.ret(1);
			else
				changed();
			return;
		case 0x59:
			if (!pointer) {
				call.fail(error_no_access);
				return;
			}
			call.store_pointer(pointer, keyboard_layout());
			call.ret(1);
			return;
		// The pointers and the icons of the system are read again: they did not change.
		case 0x57:
		case 0x58: changed(); return;
		// Changes the system takes and does nothing about: the power savers of old screens, the input language and how far a window is
		// dragged before it is arranged.
		case 0x51: case 0x52: case 0x55: case 0x56: case 0x5a: case 0x5b: case 0x79: case 0x7b: case 0x7f: case 0x81: case 0x83: case 0x85: case 0x87:
		case 0x89: case 0x8b: call.ret(1); return;
		case 0x15:
		case 0x61: call.ret(0); return;
		// What the system does not know, 32-bit programs are told that it is not there.
		default: call.fail(call.pointer_width() == 4 && action > 0x98 ? 120 : error_parameter);
		}
	};
	registry.add("SystemParametersInfoW", 4, [inform](ApiCall &call) { inform(call, false); });
	registry.add("SystemParametersInfoA", 4, [inform](ApiCall &call) { inform(call, true); });

	registry.add("GetDoubleClickTime", 0, [this](ApiCall &call) { call.ret(double_click_time); });
	// 0 stands for the usual time, and none is longer than five seconds.
	registry.add("SetDoubleClickTime", 1, [this](ApiCall &call) {
		constexpr uint32_t usual = 500, longest = 5000;
		const auto time = call.u32(0) ? std::min(call.u32(0), longest) : usual;
		set_panel_value({mouse_place, u"DoubleClickSpeed", text_type, registry_text(digits(time))}, false);
		apply_panel();
		call.ret(1);
	});
	registry.add("SwapMouseButton", 1, [this](ApiCall &call) {
		const bool swapped = objects.nonclient_metrics().swapped_buttons;
		set_panel_value({mouse_place, u"SwapMouseButtons", text_type, registry_text(call.u32(0) ? u"1" : u"0")}, false);
		apply_panel();
		call.ret(swapped);
	});
	registry.add("GetCaretBlinkTime", 0, [this](ApiCall &call) { call.ret(caret_blink); });
	registry.add("SetCaretBlinkTime", 1, [this](ApiCall &call) {
		caret_blink = call.u32(0);
		call.ret(1);
	});
}

}
