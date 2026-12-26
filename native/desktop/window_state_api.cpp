#include "windows.h"
#include "nt/text.h"

#include <cstring>

// Windows seen from outside: printed, minimized and asked after, the properties programs hang on them, and messages for all of them.

namespace raven {

namespace {

constexpr uint32_t error_access_denied = 5, error_invalid_parameter = 87, error_invalid_window = 1400;
constexpr uint32_t copy_pixels = 0x00cc0020;

}

// PrintWindow(window, device context, flags): the window's pixels, or its client area with PW_CLIENTONLY. A window that is shown has them
// already, whatever drew them; a hidden one is asked to draw itself.
void NativeWindows::print_window(ApiCall &call, const ApiHandler &blit)
{
	const uint64_t handle = call[0];
	const auto *window = std::as_const(objects).window(handle);
	if (!window || !objects.dc(call[1])) {
		call.fail(window ? 6 : error_invalid_window);
		return;
	}
	const bool client = call.u32(2) & 1;
	if (!objects.window_visible(handle)) {
		// WM_PRINT with the children, the client area, its background and, for the whole window, its frame.
		send(handle, 0x317, call[1], client ? 0x1c : 0x1e);
		call.ret(1);
		return;
	}
	if (window->needs_paint())
		send(handle, 0x0f, 0, 0);
	prepare_surface(handle);
	window = std::as_const(objects).window(handle);
	if (!window) {
		call.fail(error_invalid_window);
		return;
	}
	DesktopDC device{window->bitmap, window->bitmap, handle};
	device.leased = true;
	const uint32_t width = uint32_t(client ? window->width : window->outer.right - window->outer.left),
		height = uint32_t(client ? window->height : window->outer.bottom - window->outer.top);
	objects.configure_window_dc(handle, device, !client);
	const auto source = objects.add(device);
	if (!source) {
		call.fail(8);
		return;
	}
	auto copy = call.with({call[1], 0, 0, width, height, source, 0, 0, copy_pixels});
	blit(copy);
	objects.erase(source);
	call.ret(copy.result);
}

// EnumProps(window, routine) and EnumPropsEx(window, routine, parameter): each property's name and value, until the routine returns FALSE.
// The routine may take properties away, so it runs over a copy.
void NativeWindows::enumerate_properties(ApiCall &call, bool wide, bool extended)
{
	const auto *window = std::as_const(objects).window(call[0]);
	if (!window) {
		call.fail(error_invalid_window, UINT32_MAX);
		return;
	}
	const auto properties = window->properties;
	uint64_t answer = UINT32_MAX;
	for (const auto &[name, value] : properties) {
		const auto narrow = to_ansi(name, system_ansi_page());
		const auto at = scratch_allocate((name.size() + 1) * 2);
		if (wide)
			call.put_wide(at, name, name.size() + 1);
		else
			call.put_narrow(at, narrow, narrow.size() + 1);
		const uint64_t arguments[] = {call[0], at, value, call[2]};
		const auto result = invoke(call[1], std::span(arguments).first(extended ? 4 : 3));
		if (result.stop != NativeStop::returned)
			throw result;
		answer = uint32_t(result.value);
		if (!answer)
			break;
	}
	call.ret(answer);
}

// BroadcastSystemMessage(flags, recipients, message, first, second): for the windows of this program and of the others. A window
// that answers a query with BROADCAST_QUERY_DENY ends it, and the call returns 0.
void NativeWindows::broadcast(ApiCall &call)
{
	constexpr uint32_t query = 0x1, ignore_current = 0x2, post_only = 0x10, send_notify = 0x100, deny = 0x424d5144, applications = 0x8;
	const uint32_t flags = call.u32(0), recipients = call[1] ? call.load<uint32_t>(call[1]) : 0;
	// Flags and components nobody knows are refused.
	if ((flags & ~0x1ffU) || (recipients & ~0x1fU)) {
		call.fail(87);
		return;
	}
	// Only drivers asked for: there are none that programs could reach.
	if (recipients && !(recipients & applications)) {
		call.ret(uint32_t(-1));
		return;
	}
	if (!(flags & ignore_current))
		for (const auto handle : top_level_windows()) {
			if (!std::as_const(objects).window(handle))
				continue;
			if ((flags & (post_only | send_notify)) && !(flags & query))
				post(handle, call.u32(2), call[3], call[4]);
			else if (uint32_t(send(handle, call.u32(2), call[3], call[4])) == deny && (flags & query)) {
				call.ret(0);
				return;
			}
		}
	for (const auto handle : foreign_top_level_windows())
		try {
			if ((flags & (post_only | send_notify)) && !(flags & query))
				post(handle, call.u32(2), call[3], call[4]);
			else if (const auto answer = send_foreign(handle, call.u32(2), call[3], call[4], std::chrono::seconds(5));
				answer && uint32_t(*answer) == deny && (flags & query)) {
				call.ret(0);
				return;
			}
		} catch (uint32_t) {}
	if (call[1])
		call.store<uint32_t>(call[1], applications);
	call.ret(1);
}

void NativeWindows::register_state_api(ApiRegistry &registry)
{
	registry.add("PrintWindow", 3, [this, &registry](ApiCall &call) {
		const auto blit = registry.find("BitBlt");
		if (blit)
			print_window(call, blit->second);
		else
			call.fail(120);
	});
	// A program that runs here takes its messages; one that does not is not told from one that is busy.
	registry.add("IsHungAppWindow", 1, [](ApiCall &call) { call.ret(0); });
	const auto show = [this](ApiCall &call, uint32_t command, bool answer_shown) {
		if (!std::as_const(objects).window(call[0])) {
			call.fail(error_invalid_window);
			return;
		}
		try {
			const bool before = show_window(call[0], command);
			call.ret(answer_shown ? before : 1);
		} catch (const uint32_t &error) {
			call.fail(error);
		}
	};
	registry.add("CloseWindow", 1, [show](ApiCall &call) { show(call, 2, false); });
	registry.add("OpenIcon", 1, [show](ApiCall &call) { show(call, 9, false); });
	registry.add("ShowWindowAsync", 2, [show](ApiCall &call) { show(call, call.u32(1), true); });
	for (const bool wide : {true, false}) {
		const std::string letter = wide ? "W" : "A";
		registry.add("EnumProps" + letter, 2, [this, wide](ApiCall &call) { enumerate_properties(call, wide, false); });
		registry.add("EnumPropsEx" + letter, 3, [this, wide](ApiCall &call) { enumerate_properties(call, wide, true); });
		registry.add("BroadcastSystemMessage" + letter, 5, [this](ApiCall &call) { broadcast(call); });
		registry.add("BroadcastSystemMessageEx" + letter, 6, [this](ApiCall &call) { broadcast(call); });
	}
	registry.add("BroadcastSystemMessage", 5, [this](ApiCall &call) { broadcast(call); });
	// Messages sent between threads run the window procedure on the sender's thread, so none waits for a reply.
	// ReplyMessage: the thread that sent the message being handled goes on with this answer while the window is still at it.
	registry.add("ReplyMessage", 1, [this](ApiCall &call) {
		const auto found = handled.find(environment.thread_id());
		const auto item = found == handled.end() || found->second.empty() ? nullptr : found->second.back();
		if (!item || item->replied) {
			call.ret(0);
			return;
		}
		item->result = call[0];
		item->replied = item->done = true;
		tell(item->from);
		call.ret(1);
	});
	// Where the message being handled came from: ISMEX_SEND 1, ISMEX_NOTIFY 2, ISMEX_CALLBACK 4 and ISMEX_REPLIED 8.
	registry.add("InSendMessageEx", 1, [this](ApiCall &call) { call.ret(sent_state(environment.thread_id())); });
	registry.add("InSendMessage", 0, [this](ApiCall &call) { call.ret((sent_state(environment.thread_id()) & 9) == 1); });
	// The colours are the desktop theme's, not one program's to change.
	registry.add("SetSysColors", 3, [](ApiCall &call) { call.fail(error_access_denied); });
	// The shell tells no window of the others that come and go.
	for (const char *name : {"RegisterShellHookWindow", "DeregisterShellHookWindow"})
		registry.add(name, 1, [this](ApiCall &call) {
			if (std::as_const(objects).window(call[0]))
				call.ret(1);
			else
				call.fail(error_invalid_window);
		});
	registry.add("DrawAnimatedRects", 4, [](ApiCall &call) { call.ret(1); });
	registry.add("GetProcessDefaultLayout", 1, [this](ApiCall &call) {
		if (!call[0]) {
			call.fail(998);
			return;
		}
		call.store<uint32_t>(call[0], default_layout);
		call.ret(1);
	});
	registry.add("SetProcessDefaultLayout", 1, [this](ApiCall &call) {
		if (call.u32(0) & ~1U) {
			call.fail(error_invalid_parameter);
			return;
		}
		default_layout = call.u32(0);
		call.ret(1);
	});
	registry.add("SetDisplayAutoRotationPreferences", 1, [this](ApiCall &call) {
		rotation_preferences = call.u32(0);
		call.ret(1);
	});
	registry.add("GetDisplayAutoRotationPreferences", 1, [this](ApiCall &call) {
		if (!call[0]) {
			call.fail(error_invalid_parameter);
			return;
		}
		call.store<uint32_t>(call[0], rotation_preferences);
		call.ret(1);
	});

	// Whether touch input was asked for, and how (TWF_FINETOUCH, TWF_WANTPALM).
	registry.add("RegisterTouchWindow", 2, [this](ApiCall &call) {
		if (!std::as_const(objects).window(call[0])) {
			call.fail(error_invalid_window);
			return;
		}
		touch_windows[call[0]] = call.u32(1);
		call.ret(1);
	});
	registry.add("UnregisterTouchWindow", 1, [this](ApiCall &call) {
		if (!std::as_const(objects).window(call[0])) {
			call.fail(error_invalid_window);
			return;
		}
		touch_windows.erase(call[0]);
		call.ret(1);
	});
	registry.add("IsTouchWindow", 2, [this](ApiCall &call) {
		const auto found = std::as_const(objects).window(call[0]) ? touch_windows.find(call[0]) : touch_windows.end();
		if (call[1])
			call.store<uint32_t>(call[1], found == touch_windows.end() ? 0 : found->second);
		call.ret(found != touch_windows.end());
	});
	// The kind of keyboard: an enhanced one of 101 or 102 keys, its subtype, and its function keys.
	registry.add("GetKeyboardType", 1, [](ApiCall &call) { call.ret(call.u32(0) == 0 ? 4 : call.u32(0) == 2 ? 12 : 0); });
	// The one layout there is, US English, is what any name loads, and it cannot be unloaded.
	for (const char *name : {"LoadKeyboardLayoutW", "LoadKeyboardLayoutA"})
		registry.add(name, 2, [](ApiCall &call) { call.ret(0x04090409); });
	registry.add("LoadKeyboardLayoutEx", 3, [](ApiCall &call) { call.ret(0x04090409); });
	registry.add("UnloadKeyboardLayout", 1, [](ApiCall &call) { call.fail(error_invalid_parameter); });
	// DefRawInputProc(reports, count, header size): nothing is done by default.
	registry.add("DefRawInputProc", 3, [](ApiCall &call) { call.ret(call.u32(2) == (call.pointer_width() == 4 ? 16 : 24) ? 0 : UINT32_MAX); });
}

}
