#include "windows.h"
#include "nt/text.h"

#include <cstring>

// Windows seen from outside: printed, minimized and asked after, the properties programs hang on them, and messages for all of them.

namespace raven {

namespace {

using Names = std::initializer_list<std::pair<const char *, uint32_t>>;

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
		const auto narrow = to_ansi(name, 1252);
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
