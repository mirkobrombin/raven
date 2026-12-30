#include "windows.h"
#include "nonclient.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace raven {

namespace {

constexpr uint32_t ws_visible = 0x10000000U;

uint64_t extra_access(std::vector<uint8_t> &bytes, int32_t index, size_t width, bool write, uint64_t value)
{
	if (index < 0 || size_t(index) > bytes.size() || width > bytes.size() - size_t(index))
		throw uint32_t(1413);
	uint64_t previous = 0;
	std::memcpy(&previous, bytes.data() + index, width);
	if (write)
		std::memcpy(bytes.data() + index, &value, width);
	return previous;
}

}

// The metrics that are sizes of the interface's parts, which the resolution scales. Counts, flags and what follows from the size of the
// screen are not among them.
static bool part_size(int32_t index)
{
	constexpr int32_t sizes[] = {2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 18, 20, 21, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 45, 46, 47,
		48, 49, 50, 51, 52, 53, 54, 55, 57, 58, 68, 69, 71, 72, 83, 84, 92};
	return std::find(std::begin(sizes), std::end(sizes), index) != std::end(sizes);
}

static uint32_t plain_metric(const DesktopMetrics &screen, int32_t index)
{
	switch (index) {
	case 0: return uint32_t(screen.screen_x);
	case 1: return uint32_t(screen.screen_y);
	case 2: case 3: return uint32_t(screen.scroll_width);
	case 9: case 10: case 20: case 21: return uint32_t(screen.scroll_height);
	case 4: return uint32_t(screen.caption);
	case 5: case 6: return uint32_t(screen.border_x);
	case 7: return uint32_t(screen.dialog_x);
	case 8: return uint32_t(screen.dialog_y);
	case 11: case 12: case 13: case 14: return 32;
	case 15: return uint32_t(screen.menu);
	case 16: return uint32_t(screen.screen_x);
	case 17: return uint32_t(screen.screen_y - screen.scaled(screen.caption));
	case 19: return 1;
	case 23: return screen.swapped_buttons;
	case 22: case 41: case 44: case 63: case 67: case 73: case 74: case 82: case 86: case 87: case 88: case 89: return 0;
	case 28: case 34: return uint32_t(128 + 2 * screen.frame_x);
	case 29: case 35: return uint32_t(31 + 2 * screen.frame_y);
	case 30: return uint32_t(screen.button_x);
	case 31: return uint32_t(screen.button_y);
	case 32: return uint32_t(screen.frame_x);
	case 33: return uint32_t(screen.frame_y);
	case 36: return uint32_t(screen.double_click_x);
	case 37: return uint32_t(screen.double_click_y);
	case 68: return uint32_t(screen.drag_x);
	case 69: return uint32_t(screen.drag_y);
	case 38: return uint32_t(screen.icon_spacing_x);
	case 39: return uint32_t(screen.icon_spacing_y);
	case 40: return screen.menus_to_the_left;
	case 70: return screen.show_sounds;
	case 42: return 0;
	case 43: return 3;
	case 45: case 46: return 2;
	case 47: case 48: return 160;
	case 49: case 50: return 16;
	case 51: return uint32_t(screen.small_caption);
	case 52: return uint32_t(screen.small_button_x);
	case 53: return uint32_t(screen.small_button_y);
	case 54: return uint32_t(screen.menu_button);
	case 55: return uint32_t(screen.menu);
	case 56: return uint32_t(screen.arrange);
	case 57: return 160;
	case 58: return 24;
	// The largest size a window can be dragged to spans every monitor; a maximized one fills the primary one.
	case 59: return uint32_t(screen.virtual_screen().right - screen.virtual_screen().left + screen.scaled(8));
	case 60: return uint32_t(screen.virtual_screen().bottom - screen.virtual_screen().top + screen.scaled(8));
	case 61: return uint32_t(screen.screen_x + screen.scaled(8));
	case 62: return uint32_t(screen.screen_y + screen.scaled(8));
	case 71: case 72: return 15;
	case 75: case 91: return 1;
	case 76: return uint32_t(screen.virtual_screen().left);
	case 77: return uint32_t(screen.virtual_screen().top);
	case 78: return uint32_t(screen.virtual_screen().right - screen.virtual_screen().left);
	case 79: return uint32_t(screen.virtual_screen().bottom - screen.virtual_screen().top);
	case 80: return uint32_t(screen.monitor_count());
	case 81: return 1;
	case 83: case 84: return 1;
	case 92: return 0;
	// SM_DIGITIZER: NID_EXTERNAL_PEN and NID_READY.
	case 94: return screen.tablets ? 0x88 : 0;
	case 97: return 0;
	case 0x1000: case 0x2000: case 0x2001: return 0;
	default: return 0;
	}
}

uint32_t system_metric(const DesktopMetrics &screen, int32_t index)
{
	const auto value = plain_metric(screen, index);
	return part_size(index) ? uint32_t(screen.scaled(int32_t(value))) : value;
}

// Window and class data access: every documented index, for both widths and both character sets.
void NativeWindows::register_long_api(ApiRegistry &registry)
{
	const auto window_long = [this](ApiCall &call, bool write, bool wide) {
		auto *window = own_window(call[0]) ? objects.window(call[0]) : nullptr;
		if (!window) {
			// Another process may read the styles of a window, never change them from here.
			const int32_t asked = call.i32(1);
			const auto traits = !write && (asked == -16 || asked == -20) ? foreign_window_traits(call[0]) : std::nullopt;
			if (traits)
				call.ret(asked == -16 ? traits->style : traits->ex_style);
			else
				call.fail(1400);
			return;
		}
		const int32_t index = call.i32(1);
		const uint64_t value = write ? (wide ? call[2] : uint64_t(uint32_t(call[2]))) : 0;
		const auto narrow = [&](uint64_t result) { return wide ? result : uint64_t(uint32_t(result)); };
		try {
			if (index >= 0) {
				call.ret(narrow(extra_access(window->extra, index, wide ? 8 : 4, write, value)));
				return;
			}
			// Pointer-sized values have no 32-bit accessor on a 64-bit system; on a 32-bit one they are 32 bits wide.
			if (!wide && process.mode() != NativeMode::x86 && (index == -4 || index == -6 || index == -8)) {
				call.fail(1413);
				return;
			}
			switch (index) {
			case -21: {
				const auto previous = window->userdata;
				if (write)
					window->userdata = wide ? value : uint64_t(int64_t(int32_t(uint32_t(value))));
				call.ret(narrow(previous));
				return;
			}
			case -4: {
				const auto previous = window->procedure;
				if (write) {
					if (!value) {
						call.fail(87);
						return;
					}
					window->procedure = wide_procedure(value);
				}
				call.ret(narrow(previous));
				return;
			}
			case -6: {
				const auto previous = window->instance;
				if (write)
					window->instance = value;
				call.ret(narrow(previous));
				return;
			}
			case -12: {
				const auto previous = window->child_id;
				if (write)
					window->child_id = value;
				call.ret(narrow(previous));
				return;
			}
			case -8: {
				const auto previous = window->parent ? window->parent : window->owner;
				if (write) {
					if (window->parent) {
						const uint64_t arguments[] = {call[0], value};
						(void)arguments;
						window->parent = value;
					} else {
						window->owner = value;
					}
				}
				call.ret(narrow(previous));
				return;
			}
			case -16:
			case -20: {
				const bool style = index == -16;
				// The index travels in the message as a signed word of the program's own width.
				const uint64_t index_word = process.mode() == NativeMode::x86 ? uint64_t(uint32_t(index)) : uint64_t(int64_t(index));
				const uint32_t previous = style ? window->style : window->ex_style;
				if (write) {
					uint32_t next = uint32_t(value);
					// The window may adjust the change before it applies.
					const auto scratch = scratch_allocate(8);
					std::vector<uint8_t> bytes(8);
					std::memcpy(bytes.data(), &previous, 4);
					std::memcpy(bytes.data() + 4, &next, 4);
					process.write_memory(scratch, bytes);
					send(call[0], 0x7c, index_word, scratch);
					if (!std::as_const(objects).window(call[0]))
						return;
					const auto changed = process.read_memory(scratch, 8);
					std::memcpy(&next, changed.data() + 4, 4);
					window = objects.window(call[0]);
					if (style) {
						window->style = next;
						const bool visible = (next & ws_visible) != 0;
						if (visible != window->visible)
							window->visible = visible;
					} else {
						// Only SetWindowPos puts a window above all others, or takes it from there.
						next = (next & ~8U) | (window->ex_style & 8U);
						window->ex_style = next;
					}
					std::memcpy(bytes.data() + 4, &next, 4);
					process.write_memory(scratch, bytes);
					send(call[0], 0x7d, index_word, scratch);
					publish_traits(call[0]);
					if (std::as_const(objects).window(call[0]) && objects.window_visible(call[0])) {
						invalidate_tree(call[0], true);
						drawing(call[0]);
					}
				}
				call.ret(previous);
				return;
			}
			default:
				call.fail(1413);
			}
		} catch (const uint32_t &error) {
			call.fail(error);
		}
	};
	for (const auto *name : {"GetWindowLongW", "GetWindowLongA"})
		registry.add(name, 2, [=](ApiCall &call) { window_long(call, false, false); });
	for (const auto *name : {"GetWindowLongPtrW", "GetWindowLongPtrA"})
		registry.add(name, 2, [=](ApiCall &call) { window_long(call, false, true); });
	for (const auto *name : {"SetWindowLongW", "SetWindowLongA"})
		registry.add(name, 3, [=](ApiCall &call) { window_long(call, true, false); });
	for (const auto *name : {"SetWindowLongPtrW", "SetWindowLongPtrA"})
		registry.add(name, 3, [=](ApiCall &call) { window_long(call, true, true); });

	const auto class_long = [this](ApiCall &call, bool write, bool wide) {
		const auto *window = std::as_const(objects).window(call[0]);
		if (!window) {
			call.fail(1400);
			return;
		}
		auto *definition = objects.window_class(window->class_id);
		const int32_t index = call.i32(1);
		const uint64_t value = write ? (wide ? call[2] : uint64_t(uint32_t(call[2]))) : 0;
		const auto narrow = [&](uint64_t result) { return wide ? result : uint64_t(uint32_t(result)); };
		try {
			if (index >= 0) {
				call.ret(narrow(extra_access(definition->extra, index, wide ? 8 : 4, write, value)));
				return;
			}
			const auto exchange = [&](uint64_t &field) {
				const auto previous = field;
				if (write)
					field = value;
				call.ret(narrow(previous));
			};
			switch (index) {
			case -32: call.ret(definition->atom); return;
			case -26: {
				uint64_t style = definition->style;
				const auto previous = style;
				if (write)
					definition->style = uint32_t(value);
				call.ret(narrow(previous));
				return;
			}
			case -20: call.ret(definition->extra.size()); return;
			case -18: {
				const auto previous = definition->window_extra;
				if (write)
					definition->window_extra = uint32_t(value);
				call.ret(previous);
				return;
			}
			case -16: exchange(definition->instance); return;
			case -24: {
				const auto previous = definition->procedure;
				if (write)
					definition->procedure = wide_procedure(value);
				call.ret(narrow(previous));
				return;
			}
			case -10: exchange(definition->background); return;
			case -12: exchange(definition->cursor); return;
			case -14: exchange(definition->icon); return;
			case -34: {
				uint64_t small = 0;
				exchange(small);
				return;
			}
			case -8: call.ret(0); return;
			default: call.fail(1413);
			}
		} catch (const uint32_t &error) {
			call.fail(error);
		}
	};
	for (const auto *name : {"GetClassLongW", "GetClassLongA"})
		registry.add(name, 2, [=](ApiCall &call) { class_long(call, false, false); });
	for (const auto *name : {"GetClassLongPtrW", "GetClassLongPtrA"})
		registry.add(name, 2, [=](ApiCall &call) { class_long(call, false, true); });
	for (const auto *name : {"SetClassLongW", "SetClassLongA"})
		registry.add(name, 3, [=](ApiCall &call) { class_long(call, true, false); });
	for (const auto *name : {"SetClassLongPtrW", "SetClassLongPtrA"})
		registry.add(name, 3, [=](ApiCall &call) { class_long(call, true, true); });
	// The words of a window or a class: two of its extra bytes, or the low half of what the index names.
	const auto word_of = [this, window_long, class_long](ApiCall &call, bool write, bool of_class) {
		const auto *window = std::as_const(objects).window(call[0]);
		if (!window) {
			call.fail(1400);
			return;
		}
		if (call.i32(1) < 0) {
			ApiCall whole(call.process, call.environment, write ? std::vector<uint64_t>{call[0], call[1], uint16_t(call[2])} : std::vector<uint64_t>{call[0], call[1]});
			if (of_class)
				class_long(whole, write, true);
			else
				window_long(whole, write, true);
			call.ret(uint16_t(whole.result));
			return;
		}
		auto &extra = of_class ? objects.window_class(window->class_id)->extra : objects.window(call[0])->extra;
		try {
			call.ret(extra_access(extra, call.i32(1), 2, write, write ? uint16_t(call[2]) : 0));
		} catch (const uint32_t &error) {
			call.fail(error);
		}
	};
	registry.add("GetWindowWord", 2, [word_of](ApiCall &call) { word_of(call, false, false); });
	registry.add("SetWindowWord", 3, [word_of](ApiCall &call) { word_of(call, true, false); });
	registry.add("GetClassWord", 2, [word_of](ApiCall &call) { word_of(call, false, true); });
	registry.add("SetClassWord", 3, [word_of](ApiCall &call) { word_of(call, true, true); });
	registry.add("CallWindowProcW", 5, [this](ApiCall &call) {
		if (!call[0]) {
			call.fail(87);
			return;
		}
		const uint64_t arguments[] = {call[1], call[2], call[3], call[4]};
		const auto result = invoke(call[0], arguments);
		if (result.stop != NativeStop::returned)
			throw result;
		call.ret(result.value);
	});

	// System metrics: the classic desktop values; the frame values come from the nonclient metrics in use.
	// The frame a style adds around a client rectangle, at a given DPI.
	registry.add("AdjustWindowRectExForDpi", 5, [this](ApiCall &call) {
		const uint32_t dpi = call.u32(4);
		if (!call[0] || !dpi) {
			call.fail(87);
			return;
		}
		const auto bytes = call.read(call[0], 16);
		int32_t value[4];
		std::memcpy(value, bytes.data(), 16);
		auto metrics = objects.nonclient_metrics();
		metrics.dpi = dpi;
		const auto frame = adjust_window_rect(metrics, {value[0], value[1], value[2], value[3]}, call.u32(1), call.u32(2) != 0, call.u32(3));
		const int32_t adjusted[4] = {frame.left, frame.top, frame.right, frame.bottom};
		call.write(call[0], std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(adjusted), 16));
		call.ret(1);
	});
	// The clip rectangle: all of the screens unless the program confined the cursor.
	registry.add("GetClipCursor", 1, [this](ApiCall &call) {
		if (!call[0]) {
			call.fail(87);
			return;
		}
		const auto screen = objects.nonclient_metrics().virtual_screen();
		const std::array<int32_t, 4> whole{screen.left, screen.top, screen.right, screen.bottom};
		const auto rect = clip_rect.value_or(whole);
		call.write(call[0], std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(rect.data()), 16));
		call.ret(1);
	});
	// The program's screens can be fewer than the host's outputs. A full-screen program can confine the pointer to all of them.
	registry.add("ClipCursor", 1, [this](ApiCall &call) {
		const auto screen = objects.nonclient_metrics().virtual_screen();
		std::optional<std::array<int32_t, 4>> rect;
		if (call[0]) {
			const auto bytes = call.read(call[0], 16);
			std::array<int32_t, 4> value{};
			std::memcpy(value.data(), bytes.data(), 16);
			value[0] = std::max(value[0], screen.left);
			value[1] = std::max(value[1], screen.top);
			value[2] = std::min(value[2], screen.right);
			value[3] = std::min(value[3], screen.bottom);
			if (value[2] < value[0] || value[3] < value[1]) {
				call.fail(87);
				return;
			}
			if (DesktopRect{value[0], value[1], value[2], value[3]} != screen)
				rect = value;
			else if (const auto *window = std::as_const(objects).window(active);
				window && !window->parent && objects.window_visible(active) && full_screen(*window))
				rect = value;
		}
		uint64_t window = 0;
		if (rect) {
			// The window that holds the rectangle: the active one when it does, otherwise the first visible top-level window that does.
			const int32_t cx = ((*rect)[0] + (*rect)[2]) / 2, cy = ((*rect)[1] + (*rect)[3]) / 2;
			const auto holds = [&](uint64_t handle) {
				const auto *candidate = std::as_const(objects).window(handle);
				return candidate && !candidate->parent && objects.window_visible(handle) && cx >= candidate->outer.left &&
					cx < candidate->outer.right && cy >= candidate->outer.top && cy < candidate->outer.bottom;
			};
			if (active && holds(active))
				window = active;
			else
				for (const auto handle : objects.window_handles())
					if (holds(handle)) {
						window = handle;
						break;
					}
		}
		clip_rect = rect;
		if (presentation.confine) {
			if (clip_window && clip_window != window)
				presentation.confine(clip_window, std::nullopt);
			clip_window = window;
			if (window) {
				const auto *target = std::as_const(objects).window(window);
				presentation.confine(window, std::array<int32_t, 4>{(*rect)[0] - target->outer.left, (*rect)[1] - target->outer.top,
					(*rect)[2] - target->outer.left, (*rect)[3] - target->outer.top});
			}
		}
		call.ret(1);
	});
	// The feedback shown for pen and touch, and which gestures a window wants: input arrives as mouse input, so the settings are accepted.
	registry.add("SetWindowFeedbackSetting", 5, [](ApiCall &call) { call.ret(1); });
	registry.add("SetGestureConfig", 5, [](ApiCall &call) { call.ret(1); });
	registry.add("GetSystemMetrics", 1, [this](ApiCall &call) { call.ret(system_metric(objects.nonclient_metrics(), call.i32(0))); });
	// The metrics at another DPI: sizes of interface parts scale, counts, flags and screen sizes do not.
	registry.add("GetSystemMetricsForDpi", 2, [this](ApiCall &call) {
		const int32_t index = call.i32(0);
		const uint32_t dpi = call.u32(1);
		if (!dpi) {
			call.fail(87);
			return;
		}
		auto metrics = objects.nonclient_metrics();
		metrics.dpi = dpi;
		call.ret(system_metric(metrics, index));
	});
}

}
