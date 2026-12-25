#include "windows.h"
#include "nt/shared_names.h"
#include "nt/raven_input.h"
#include "nt/text.h"

#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <utility>

namespace raven {

static uint64_t &message_extra_info()
{
	thread_local uint64_t value = 0;
	return value;
}

namespace {

struct Rect {
	int32_t left, top, right, bottom;
	bool empty() const { return right <= left || bottom <= top; }
};

Rect read_rect(ApiCall &call, uint64_t address)
{
	const auto bytes = call.read(address, 16);
	Rect rect;
	std::memcpy(&rect, bytes.data(), 16);
	return rect;
}

void write_rect(ApiCall &call, uint64_t address, const Rect &rect)
{
	call.write(address, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(&rect), 16));
}

// RAWINPUT: the header (type, size, device, wParam), then RAWMOUSE (flags, button flags and data, raw buttons, last X and Y, extra) from
// the mouse, device 1, or RAWKEYBOARD (make code, flags, reserved, virtual key, message, extra) from the keyboard, device 2.
std::vector<uint8_t> raw_input_bytes(uint32_t type,const std::array<int32_t,6> &values,size_t width,uint64_t wparam=0)
{
	const size_t header=width==4 ? 16 : 24;
	const bool keyboard=type==1;
	std::vector<uint8_t> bytes(header+(keyboard ? 16 : 24));
	const auto put=[&](size_t at,uint64_t value,size_t length) { std::memcpy(bytes.data()+at,&value,length); };
	put(0,type,4); put(4,bytes.size(),4); put(8,keyboard ? 2 : 1,width); put(8+width,wparam,width);
	if (keyboard) {
		put(header,uint16_t(values[0]),2); put(header+2,uint16_t(values[1]),2);
		put(header+6,uint16_t(values[2]),2); put(header+8,uint32_t(values[3]),4);
	} else {
		put(header+4,uint16_t(values[2]),2); put(header+6,uint16_t(int16_t(values[3])),2);
		put(header+12,uint32_t(values[0]),4); put(header+16,uint32_t(values[1]),4);
	}
	return bytes;
}

}

void NativeWindows::take_input()
{
	const auto me=environment.thread_id();
	if (presentation.poll)
		for (const auto &event : presentation.poll(std::chrono::milliseconds(0))) pending_events.push_back(event);
	for (auto remaining=pending_events.size();remaining;--remaining) {
		const auto event=pending_events.front(); pending_events.pop_front();
		if (event.window && (!std::as_const(objects).window(event.window) || !std::as_const(objects).window(event.window)->visible)) continue;
		const auto thread=owner(event.window ? event.window : focus);
		if (thread && thread!=me) pending_events.push_back(event);
		else receive(event);
	}
}

void NativeWindows::register_api(ApiRegistry &registry)
{
	register_message_api(registry);
	register_input_api(registry);
	register_pointer_api(registry);
	register_manager_api(registry);
	register_menu_api(registry);
	register_ext_api(registry);
	register_scroll_api(registry);
	register_long_api(registry);
	register_state_api(registry);
	register_ansi_api(registry);
	register_theme_api(registry);
	register_composition_api(registry);

	// The update region of a window, from any thread: the thread that owns the window hears of it through the tell hook
	// (DesktopObjects::invalidated), so these are answered beside the turn as well.
	for (const bool invalidate : {true, false})
		registry.add(invalidate ? "InvalidateRect" : "ValidateRect", invalidate ? 3 : 2, [this, invalidate](ApiCall &call) {
			if (!call[0]) {
				call.fail(120);
				return;
			}
			const auto *window = std::as_const(objects).window(call[0]);
			if (!window) {
				call.fail(1400);
				return;
			}
			DesktopRect rect{0, 0, window->width, window->height};
			if (call[1]) {
				const auto given = read_rect(call, call[1]);
				rect = {std::max(given.left, 0), std::max(given.top, 0), std::min(given.right, window->width), std::min(given.bottom, window->height)};
			}
			if (!(invalidate ? objects.invalidate(call[0], rect, call[2] != 0) : objects.validate(call[0], rect))) {
				call.fail(8);
				return;
			}
			call.ret(1);
		});

	// The device context of a window that already has its surface, taken and released from any thread. The screen's, those of other
	// processes' windows and a first surface, which maps memory into the guest, are left to the window dispatch.
	for (const bool whole : {false, true})
		registry.add(whole ? "GetWindowDC" : "GetDC", 1, [this, whole](ApiCall &call) {
			const auto *window = call[0] ? std::as_const(objects).window(call[0]) : nullptr;
			if (!window || call[0] == desktop_window() || !window->dc)
				throw ApiDeclined{};
			DesktopDC device{window->bitmap, window->bitmap, call[0]};
			device.leased = true;
			objects.configure_window_dc(call[0], device, whole);
			const uint64_t context = objects.add(device);
			if (!context)
				throw uint32_t(8);
			call.ret(context);
		});
	registry.add("ReleaseDC", 2, [this](ApiCall &call) {
		if (!call[0] || call[0] == desktop_window() || !std::as_const(objects).window(call[0]))
			throw ApiDeclined{};
		const auto *device = objects.dc(call[1]);
		if (!device || !device->leased || device->window != call[0])
			throw uint32_t(1400);
		call.ret(objects.erase(call[1]));
	});

	// A peek at the calling thread's own queue, beside the turn; in the turn, and for what retrieve leaves to it, the window dispatch.
	registry.add("PeekMessageW", 5, [this](ApiCall &call) {
		if (!call.alone)
			throw ApiDeclined{};
		const std::array<uint64_t, 5> arguments{call[0], call[1], call[2], call[3], call[4]};
		const std::function<void(uint64_t, std::span<const uint8_t>)> write = [&call](uint64_t address, std::span<const uint8_t> bytes) {
			call.write(address, bytes);
		};
		call.ret(retrieve(arguments, false, &write));
	});

	// Rectangle helpers are pure arithmetic on guest RECTs.
	registry.add("InflateRect", 3, [](ApiCall &call) {
		auto rect = read_rect(call, call[0]);
		rect.left -= call.i32(1);
		rect.right += call.i32(1);
		rect.top -= call.i32(2);
		rect.bottom += call.i32(2);
		write_rect(call, call[0], rect);
		call.ret(1);
	});
	registry.add("OffsetRect", 3, [](ApiCall &call) {
		auto rect = read_rect(call, call[0]);
		rect.left += call.i32(1);
		rect.right += call.i32(1);
		rect.top += call.i32(2);
		rect.bottom += call.i32(2);
		write_rect(call, call[0], rect);
		call.ret(1);
	});
	registry.add("SetRectEmpty", 1, [](ApiCall &call) {
		write_rect(call, call[0], {0, 0, 0, 0});
		call.ret(1);
	});
	registry.add("CopyRect", 2, [](ApiCall &call) {
		write_rect(call, call[0], read_rect(call, call[1]));
		call.ret(1);
	});
	registry.add("EqualRect", 2, [](ApiCall &call) {
		const auto a = read_rect(call, call[0]), b = read_rect(call, call[1]);
		call.ret(a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom);
	});
	registry.add("IsRectEmpty", 1, [](ApiCall &call) { call.ret(read_rect(call, call[0]).empty()); });
	registry.add("IntersectRect", 3, [](ApiCall &call) {
		const auto a = read_rect(call, call[1]), b = read_rect(call, call[2]);
		Rect result{std::max(a.left, b.left), std::max(a.top, b.top), std::min(a.right, b.right), std::min(a.bottom, b.bottom)};
		const bool empty = a.empty() || b.empty() || result.empty();
		write_rect(call, call[0], empty ? Rect{0, 0, 0, 0} : result);
		call.ret(!empty);
	});
	registry.add("UnionRect", 3, [](ApiCall &call) {
		const auto a = read_rect(call, call[1]), b = read_rect(call, call[2]);
		Rect result;
		if (a.empty() && b.empty()) result = {0, 0, 0, 0};
		else if (a.empty()) result = b;
		else if (b.empty()) result = a;
		else result = {std::min(a.left, b.left), std::min(a.top, b.top), std::max(a.right, b.right), std::max(a.bottom, b.bottom)};
		write_rect(call, call[0], result);
		call.ret(!(a.empty() && b.empty()));
	});

	// Character classification follows the invariant (en-US) rules of the Windows ANSI/Unicode helpers.
	registry.add("CharUpperW", 1, [](ApiCall &call) {
		if (call[0] <= 0xffff) {
			call.ret(upper_case(char16_t(call[0])));
			return;
		}
		auto text = call.wide(call[0]);
		for (auto &character : text) character = upper_case(character);
		call.put_wide(call[0], text, text.size() + 1);
		call.ret(call[0]);
	});
	registry.add("CharLowerW", 1, [](ApiCall &call) {
		if (call[0] <= 0xffff) {
			call.ret(fold_case(char16_t(call[0])));
			return;
		}
		auto text = call.wide(call[0]);
		for (auto &character : text) character = fold_case(character);
		call.put_wide(call[0], text, text.size() + 1);
		call.ret(call[0]);
	});
	// The Buff forms change that many characters in place, zeros included, and answer how many they processed.
	for (const bool lower : {true, false})
		registry.add(lower ? "CharLowerBuffW" : "CharUpperBuffW", 2, [lower](ApiCall &call) {
			if (!call[0] || !call.u32(1)) {
				call.ret(0);
				return;
			}
			auto bytes = call.read(call[0], size_t(call.u32(1)) * 2);
			for (size_t at = 0; at + 1 < bytes.size(); at += 2) {
				const auto character = char16_t(bytes[at] | bytes[at + 1] << 8);
				const char16_t changed = lower ? fold_case(character) : upper_case(character);
				bytes[at] = uint8_t(changed);
				bytes[at + 1] = uint8_t(changed >> 8);
			}
			call.write(call[0], bytes);
			call.ret(call.u32(1));
		});
	registry.add("IsCharAlphaW", 1, [](ApiCall &call) { call.ret(std::iswalpha(wint_t(call.u32(0) & 0xffff)) != 0); });
	registry.add("IsCharAlphaNumericW", 1, [](ApiCall &call) { call.ret(std::iswalnum(wint_t(call.u32(0) & 0xffff)) != 0); });
	registry.add("IsCharLowerW", 1, [](ApiCall &call) { call.ret(std::iswlower(wint_t(call.u32(0) & 0xffff)) != 0); });
	registry.add("IsCharUpperW", 1, [](ApiCall &call) { call.ret(std::iswupper(wint_t(call.u32(0) & 0xffff)) != 0); });
	registry.add("MessageBeep", 1, [](ApiCall &call) { call.ret(1); });
	registry.add("LockWindowUpdate", 1, [](ApiCall &call) { call.ret(1); });
	registry.add("NotifyWinEvent", 4, [](ApiCall &) {});
	registry.add("FlashWindowEx", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("GetDoubleClickTime", 0, [this](ApiCall &call) { call.ret(double_click_time); });
	// 0 stands for the usual time, and none is longer than five seconds.
	registry.add("SetDoubleClickTime", 1, [this](ApiCall &call) {
		constexpr uint32_t usual = 500, longest = 5000;
		double_click_time = call.u32(0) ? std::min(call.u32(0), longest) : usual;
		call.ret(1);
	});
	// The host swaps the buttons of its mouse before they get here, so a program finds them as they are and cannot swap them.
	registry.add("SwapMouseButton", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("GetCaretBlinkTime", 0, [](ApiCall &call) { call.ret(530); });
	registry.add("GetKeyboardLayout", 1, [](ApiCall &call) { call.ret(0x04090409); });
	// The extra information of a thread's last message: what the thread itself set, since no input source attaches any.
	registry.add("GetMessageExtraInfo", 0, [](ApiCall &call) { call.ret(message_extra_info()); });
	registry.add("SetMessageExtraInfo", 1, [](ApiCall &call) {
		const uint64_t previous = message_extra_info();
		message_extra_info() = call[0];
		call.ret(previous);
	});
	// The one keyboard layout, US English, by its KLID.
	registry.add("GetKeyboardLayoutNameW", 1, [](ApiCall &call) {
		call.put_wide(call[0], u"00000409", 9);
		call.ret(1);
	});
	registry.add("GetKeyboardLayoutNameA", 1, [](ApiCall &call) {
		call.put_narrow(call[0], "00000409", 9);
		call.ret(1);
	});
	// Activating a layout gives back the one it replaces. With one layout loaded, it and the previous (0) or next (1) one are that layout;
	// the handle of a layout that is not loaded activates nothing.
	registry.add("ActivateKeyboardLayout", 2, [](ApiCall &call) {
		constexpr uint64_t loaded = 0x04090409;
		const uint64_t layout = call[0] & 0xffffffffu;
		if (layout != loaded && layout > 1) {
			call.fail(87);
			return;
		}
		call.ret(loaded);
	});
	// Only the window that switches between applications describes its items, and no window of the desktop is one.
	registry.add("GetAltTabInfoW", 5, [](ApiCall &call) { call.fail(1400); });
	registry.add("GetAltTabInfoA", 5, [](ApiCall &call) { call.fail(1400); });
	// When the user last gave input, in GetTickCount's clock; the session counts as just used.
	registry.add("GetLastInputInfo", 1, [&registry](ApiCall &call) {
		if (!call[0] || call.load<uint32_t>(call[0]) != 8) {
			call.fail(87);
			return;
		}
		uint64_t now = 0;
		if (const auto ticks = registry.find("GetTickCount")) {
			ApiCall inner(call.process, call.environment, {});
			ticks->second(inner);
			now = inner.result;
		}
		call.store<uint32_t>(call[0] + 4, uint32_t(now));
		call.ret(1);
	});
	// The handles a process holds in the window system: windows, device contexts and drawing objects are one table here.
	registry.add("GetGuiResources", 2, [this](ApiCall &call) {
		const auto flags = call.u32(1);
		if (flags > 4 || flags == 3) {
			call.fail(87);
			return;
		}
		call.ret(std::max<size_t>(1, objects.count()));
	});
	// CURSORINFO: its size, whether the cursor shows, the cursor and where it is.
	registry.add("GetCursor", 0, [this](ApiCall &call) { call.ret(current_cursor); });
	registry.add("GetCursorInfo", 1, [this](ApiCall &call) {
		const size_t width = call.pointer_width();
		if (!call[0] || call.load<uint32_t>(call[0]) != (width == 4 ? 20 : 24)) {
			call.fail(87, 0);
			return;
		}
		call.store<uint32_t>(call[0] + 4, cursor_count >= 0);
		call.store_pointer(call[0] + 8, current_cursor);
		call.store<int32_t>(call[0] + 8 + width, cursor_x);
		call.store<int32_t>(call[0] + 12 + width, cursor_y);
		call.ret(1);
	});
	registry.add("GetCursorPos", 1, [this](ApiCall &call) {
		call.store<int32_t>(call[0], cursor_x);
		call.store<int32_t>(call[0] + 4, cursor_y);
		call.ret(1);
	});
	// Raw input: the mouse (usage page 1, usage 2) and the keyboard (usage 6) report; RIDEV_REMOVE ends a registration and RIDEV_NOLEGACY
	// leaves out the device's ordinary messages.
	registry.add("GetRawInputDeviceList", 3, [](ApiCall &call) {
		const size_t width = call.pointer_width(), size = width == 4 ? 8 : 16;
		if (!call[1] || call.u32(2) != size || (call[0] & 3)) {
			call.fail(87, UINT32_MAX);
			return;
		}
		// The mouse is device 1 and the keyboard device 2, each a RAWINPUTDEVICELIST of handle and type.
		if (!call[0]) {
			call.store<uint32_t>(call[1], 2);
			call.ret(0);
			return;
		}
		if (call.load<uint32_t>(call[1]) < 2) {
			call.store<uint32_t>(call[1], 2);
			call.fail(122, UINT32_MAX);
			return;
		}
		std::vector<uint8_t> bytes(size * 2);
		bytes[0] = 1;
		bytes[size] = 2;
		bytes[size + (size == 8 ? 4 : 8)] = 1;
		call.write(call[0], bytes);
		call.ret(2);
	});
	for (const auto suffix : {std::string("A"), std::string("W")}) {
		registry.add("GetRawInputDeviceInfo" + suffix, 4, [suffix](ApiCall &call) {
			const bool keyboard = call[0] == 2;
			if ((call[0] != 1 && !keyboard) || !call[3] || (call[2] & 3)) {
				call.fail(call[0] != 1 && !keyboard ? 6 : 87, UINT32_MAX);
				return;
			}
			std::vector<uint8_t> bytes;
			uint32_t required = 0;
			if (call.u32(1) == 0x20000007U) {
				const std::u16string name = keyboard ? u"\\\\?\\RAVEN#KEYBOARD#0" : u"\\\\?\\RAVEN#POINTER#0";
				required = uint32_t(name.size() + 1);
				bytes.resize(required * (suffix == "W" ? 2 : 1));
				if (suffix == "W")
					std::memcpy(bytes.data(), name.c_str(), bytes.size());
				else
					for (size_t index = 0; index < name.size(); ++index)
						bytes[index] = uint8_t(name[index]);
			} else if (call.u32(1) == 0x2000000bU) {
				// RID_DEVICE_INFO: an enhanced 101-key keyboard with 12 function keys and 3 indicators, or a three-button mouse with
				// a horizontal wheel.
				const uint32_t mouse[8] = {32, 0, 1, 3, 0, 1, 0, 0}, board[8] = {32, 1, 4, 0, 1, 12, 3, 101};
				const auto &info = keyboard ? board : mouse;
				required = sizeof(info);
				bytes.resize(sizeof(info));
				std::memcpy(bytes.data(), info, sizeof(info));
			} else {
				call.fail(call.u32(1) == 0x20000005U ? 50 : 87, UINT32_MAX);
				return;
			}
			if (!call[2]) {
				call.store<uint32_t>(call[3], required);
				call.ret(0);
				return;
			}
			if (call.load<uint32_t>(call[3]) < required) {
				call.store<uint32_t>(call[3], required);
				call.fail(122, UINT32_MAX);
				return;
			}
			if (call.u32(1) == 0x2000000bU && call.load<uint32_t>(call[2]) != required) {
				call.fail(87, UINT32_MAX);
				return;
			}
			call.write(call[2], bytes);
			call.ret(bytes.size());
		});
	}
	registry.add("RegisterRawInputDevices", 3, [this](ApiCall &call) {
		const size_t width = call.pointer_width(), size = width == 4 ? 12 : 16;
		if (!call[0] || !call.u32(1) || call.u32(2) != size) {
			call.fail(87);
			return;
		}
		for (uint32_t index = 0; index < call.u32(1); ++index) {
			const uint64_t entry = call[0] + index * size;
			const uint16_t page = call.load<uint16_t>(entry), usage = call.load<uint16_t>(entry + 2);
			const uint32_t flags = call.load<uint32_t>(entry + 4);
			const uint64_t target = call.load_pointer(entry + 8);
			if (target && !std::as_const(objects).window(target)) {
				call.fail(1400);
				return;
			}
			if (page == 1 && usage == 6) {
				raw_keyboard = flags & 1 ? RawKeyboard{} : RawKeyboard{true, (flags & 0x30) == 0x30, target};
				continue;
			}
			if (page != 1 || usage != 2)
				continue;
			if (flags & 1) {
				raw_mouse = {false, false, raw_mouse.relative};
				continue;
			}
			raw_mouse.registered = true;
			raw_mouse.no_legacy = (flags & 0x30) == 0x30;
			raw_mouse.target = target;
		}
		call.ret(1);
	});
	// The devices registered, each a RAWINPUTDEVICE; without a buffer or with one too small their number alone.
	registry.add("GetRegisteredRawInputDevices", 3, [this](ApiCall &call) {
		constexpr uint32_t error_insufficient_buffer = 122, error_invalid_parameter = 87, no_legacy = 0x30;
		const size_t width = call.pointer_width(), size = width == 4 ? 12 : 16;
		if (call.u32(2) != size || !call[1]) {
			call.fail(error_invalid_parameter, UINT32_MAX);
			return;
		}
		struct Device {
			uint16_t usage;
			uint32_t flags;
			uint64_t target;
		};
		std::vector<Device> devices;
		if (raw_mouse.registered)
			devices.push_back({2, raw_mouse.no_legacy ? no_legacy : 0, raw_mouse.target});
		if (raw_keyboard.registered)
			devices.push_back({6, raw_keyboard.no_legacy ? no_legacy : 0, raw_keyboard.target});
		const uint32_t room = call.load<uint32_t>(call[1]);
		if (!call[0] || room < devices.size()) {
			call.store<uint32_t>(call[1], uint32_t(devices.size()));
			if (call[0])
				call.fail(error_insufficient_buffer, UINT32_MAX);
			else
				call.ret(0);
			return;
		}
		uint64_t at = call[0];
		for (const auto &device : devices) {
			call.store<uint16_t>(at, 1);
			call.store<uint16_t>(at + 2, device.usage);
			call.store<uint32_t>(at + 4, device.flags);
			call.store_pointer(at + 8, device.target);
			at += size;
		}
		call.ret(devices.size());
	});
	registry.add("GetRawInputData", 5, [this](ApiCall &call) {
		const size_t width = call.pointer_width(), header = width == 4 ? 16 : 24;
		const uint32_t command = call.u32(1);
		const auto found = raw_reports.find(call[0]);
		if ((command != 0x10000003U && command != 0x10000005U) || call.u32(4) != header || !call[3] || found == raw_reports.end()) {
			call.fail(found == raw_reports.end() ? 6 : 87, UINT32_MAX);
			return;
		}
		auto bytes = raw_input_bytes(found->second.type, found->second.values, width);
		const size_t size = command == 0x10000005U ? header : bytes.size();
		if (!call[2]) {
			call.store<uint32_t>(call[3], uint32_t(size));
			call.ret(0);
			return;
		}
		if (call.load<uint32_t>(call[3]) < size) {
			call.store<uint32_t>(call[3], uint32_t(size));
			call.fail(122, UINT32_MAX);
			return;
		}
		bytes.resize(size);
		call.write(call[2], bytes);
		call.ret(size);
	});
	registry.add("GetRawInputBuffer", 3, [this](ApiCall &call) {
		const size_t width=call.pointer_width(), header=width==4 ? 16 : 24;
		if (!call[1] || call.u32(2)!=header || (call[0] & (width==4 ? 7U : 3U))) {
			call.fail(87,UINT32_MAX);
			return;
		}
		try {
			const auto capacity=call[0] ? call.load<uint32_t>(call[1]) : 0;
			const auto me=environment.thread_id();
			take_input();
			std::vector<uint8_t> bytes;
			std::set<uint64_t> taken;
			for (const auto &message : messages) {
				if (message.message!=0xff || !(message.kinds & 0x400) || (message.thread && message.thread!=me)) continue;
				const auto found=raw_reports.find(message.lparam);
				if (found==raw_reports.end()) continue;
				// WOW64 buffers carry the native 24-byte header, unlike GetRawInputData's 16-byte header.
				const auto record=raw_input_bytes(found->second.type,found->second.values,8,message.wparam);
				if (!call[0] || bytes.size()+record.size()>capacity) {
					if (bytes.empty()) {
						call.store<uint32_t>(call[1],uint32_t(record.size()));
						if (call[0]) call.fail(122,UINT32_MAX); else call.ret(0);
						return;
					}
					break;
				}
				bytes.insert(bytes.end(),record.begin(),record.end());
				taken.insert(message.lparam);
			}
			if (!call[0]) call.store<uint32_t>(call[1],0);
			else if (!bytes.empty()) call.write(call[0],bytes);
			// Copy first: a bad output pointer must leave the reports available for a later read.
			std::erase_if(messages,[&](const Message &message) {
				return message.message==0xff && (message.kinds & 0x400) && (!message.thread || message.thread==me) && taken.contains(message.lparam);
			});
			for (const auto handle : taken) raw_reports.erase(handle);
			call.ret(taken.size());
		} catch (const ApiFault &) { call.fail(998,UINT32_MAX); }
	});
	// ravenhost.dll's RavenInputRead(after, records, capacity, state): DirectInput's keyboard and mouse (nt/raven_input.h).
	registry.add("RavenInputRead", 4, [this](ApiCall &call) {
		const uint32_t after=call.u32(0),capacity=call.u32(2);
		if ((capacity && !call[1]) || !call[3]) {
			call.fail(87,0);
			return;
		}
		try {
			take_input();
			const auto &journal=direct_input;
			std::vector<uint8_t> state(sizeof(RavenInputState));
			const uint32_t header[4]{journal.sequence,journal.records.empty() ? journal.sequence+1 : journal.records.front()[0],journal.buttons,0};
			const int64_t axes[3]{journal.x,journal.y,journal.z};
			std::memcpy(state.data(),header,sizeof(header));
			std::memcpy(state.data()+16,axes,sizeof(axes));
			std::memcpy(state.data()+40,journal.keys.data(),journal.keys.size());
			std::vector<uint8_t> records;
			for (const auto &record : journal.records) {
				if (record[0]<=after) continue;
				if (records.size()/sizeof(RavenInputRecord)==capacity) break;
				const uint32_t words[6]{record[0],record[1],record[2],record[3],record[4],0};
				records.insert(records.end(),reinterpret_cast<const uint8_t *>(words),reinterpret_cast<const uint8_t *>(words)+sizeof(words));
			}
			if (!records.empty()) call.write(call[1],records);
			call.write(call[3],state);
			call.ret(records.size()/sizeof(RavenInputRecord));
		} catch (const ApiFault &) { call.fail(998,0); }
	});
	registry.add("SetCursorPos", 2, [this](ApiCall &call) {
		cursor_x = call.i32(0);
		cursor_y = call.i32(1);
		update_warp_lock(true);
		call.ret(1);
	});
	registry.add("ShowCursor", 1, [this](ApiCall &call) {
		cursor_count += call.u32(0) ? 1 : -1;
		update_warp_lock(false);
		show_cursor();
		call.ret(uint32_t(cursor_count));
	});
	registry.add("SetCursor", 1, [this](ApiCall &call) {
		const auto previous = current_cursor;
		current_cursor = call[0];
		update_warp_lock(false);
		show_cursor();
		call.ret(previous);
	});
	// Message boxes need the dialog manager; until it exists the text is reported and the first button is chosen.
	const auto message_box = [](ApiCall &call, bool wide) {
		const auto text = wide ? call.wide(call[1], 8192) : from_utf8(call.narrow(call[1], 8192));
		const auto caption = call[2] ? (wide ? call.wide(call[2], 512) : from_utf8(call.narrow(call[2], 512))) : std::u16string(u"Error");
		std::fprintf(stderr, "raven: MessageBox \"%s\": %s\n", to_utf8(caption).c_str(), to_utf8(text).c_str());
		const uint32_t type = call.u32(3) & 0xf;
		// MB_OK/OKCANCEL answer IDOK, ABORTRETRYIGNORE IDABORT, YESNOCANCEL/YESNO IDYES, RETRYCANCEL IDRETRY, CANCELTRYCONTINUE IDCANCEL.
		static constexpr uint32_t answers[] = {1, 1, 3, 6, 6, 4, 2, 0};
		call.ret(type < 7 ? answers[type] : 1);
	};
	registry.add("MessageBoxW", 4, [message_box](ApiCall &call) { message_box(call, true); });
	registry.add("MessageBoxA", 4, [message_box](ApiCall &call) { message_box(call, false); });
	registry.add("GetCapture", 0, [this](ApiCall &call) { call.ret(capture && std::as_const(objects).window(capture) ? capture : 0); });
}

// The number of a window message or clipboard format by its name, the same in every process of the prefix.
uint32_t NativeWindows::registered(const std::u16string &name)
{
	const auto known = registered_messages.find(name);
	if (known != registered_messages.end())
		return known->second;
	const uint32_t number = registered_names().add(name, false);
	if (number)
		registered_messages.emplace(name, number);
	return number;
}

void NativeWindows::register_message_api(ApiRegistry &registry)
{
	// Window message names compare case-sensitively, unlike class names.
	const auto add = [this](ApiCall &call, const std::u16string &name) {
		if (name.empty()) {
			call.fail(87);
			return;
		}
		const uint32_t number = registered(name);
		if (number)
			call.ret(number);
		else
			call.fail(8);
	};
	registry.add("RegisterWindowMessageA", 1, [add](ApiCall &call) {
		const auto narrow = call.narrow(call[0], 255);
		add(call, std::u16string(narrow.begin(), narrow.end()));
	});
	registry.add("RegisterWindowMessageW", 1, [add](ApiCall &call) { add(call, call.wide(call[0], 255)); });
}

}
