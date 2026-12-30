#include "windows.h"
#include "nt/text.h"

#include <algorithm>
#include <cstring>
#include <string>

// The monitors a program can list. The primary one, whose corner is the origin of the desktop, has handle 1 and the name DISPLAY1; the
// others follow in the order the host lists them.

namespace raven {

namespace {

constexpr uint64_t handle_of(size_t index) { return index + 1; }

DesktopRect rect_at(ApiCall &call, uint64_t address)
{
	int32_t sides[4];
	std::memcpy(sides, call.read(address, sizeof sides).data(), sizeof sides);
	return {sides[0], sides[1], sides[2], sides[3]};
}

// What MonitorFromPoint and the like answer for a rectangle: the monitor that shows most of it. For one on no monitor the caller chooses:
// none, the primary one or the nearest.
uint64_t monitor_from(const DesktopMetrics &metrics, const DesktopRect &rect, uint32_t otherwise)
{
	constexpr uint32_t primary = 1;
	if (metrics.on_a_monitor(rect))
		return handle_of(metrics.nearest_monitor(rect));
	return !otherwise ? 0 : otherwise & primary ? handle_of(0) : handle_of(metrics.nearest_monitor(rect));
}

}

std::string NativeWindows::display_name(size_t monitor)
{
	return "\\\\.\\DISPLAY" + std::to_string(handle_of(monitor));
}

// A window keeps its place on the monitor as the host moves it to another one, and its size but for one that covers its monitor. The host
// alone knows where on the monitor it shows the window.
void NativeWindows::follow_monitor(uint64_t handle, int32_t x, int32_t y)
{
	const auto *window = std::as_const(objects).window(handle);
	const auto &metrics = objects.nonclient_metrics();
	// A program can keep a window off every monitor to hide it.
	if (!window || window->parent || window->style & 0x20000000U || !metrics.on_a_monitor(window->outer))
		return;
	const auto from = metrics.nearest_monitor(window->outer);
	for (size_t to = 0; to < metrics.monitor_count(); ++to) {
		const auto monitor = metrics.monitor(to);
		const auto area = monitor.area;
		const auto dpi = monitor.dpi;
		if (area.left != x || area.top != y)
			continue;
		const auto drawn = window_dpi(*window);
		const bool rescaled = dpi != drawn && dpi_context::awareness(process_context) == 2;
		if (to == from && !rescaled)
			return;
		// How far into the monitor something is stays the same in inches.
		const auto before = metrics.monitor(from).area;
		const auto size = [=](int32_t length) { return rescaled ? int32_t(int64_t(length) * dpi / drawn) : length; };
		const auto follow = [&](const DesktopRect &rect) {
			const int32_t left = area.left + size(rect.left - before.left), top = area.top + size(rect.top - before.top);
			return DesktopRect{left, top, left + size(rect.right - rect.left), top + size(rect.bottom - rect.top)};
		};
		auto outer = window->outer;
		if (window->style & 0x01000000U)
			outer = monitor.work;
		else if (full_screen(*window))
			outer = area;
		else
			outer = follow(outer);
		auto &restore = objects.window(handle)->restore;
		restore = follow(restore);
		// The host already shows the window there, so it stays and receives the next frame.
		const struct Kept {
			bool &flag;
			~Kept() { flag = false; }
		} kept{keep_host_window};
		keep_host_window = true;
		if (rescaled) {
			rescale_window(handle, dpi, outer);
			// A program that does not take the place it is offered keeps the window's size, not its monitor.
			window = std::as_const(objects).window(handle);
			if (!window || objects.nonclient_metrics().nearest_monitor(window->outer) == to)
				return;
			outer.right = outer.left + (window->outer.right - window->outer.left);
			outer.bottom = outer.top + (window->outer.bottom - window->outer.top);
		}
		place_window(handle, outer, 0, 0x14);
		return;
	}
}

std::optional<size_t> NativeWindows::display_number(ApiCall &call, uint64_t name, bool ansi) const
{
	const auto asked = ansi ? from_utf8(call.narrow(name, 32)) : call.wide(name, 64);
	for (size_t index = 0; index < std::as_const(objects).nonclient_metrics().monitor_count(); ++index)
		if (equal_fold(asked, from_utf8(display_name(index))))
			return index;
	return std::nullopt;
}

void NativeWindows::register_monitors(ApiRegistry &registry)
{
	// Calls the program back with each monitor, or with those a rectangle touches, until it answers FALSE, which is then the answer.
	registry.add("EnumDisplayMonitors", 4, [this](ApiCall &call) {
		const auto metrics = objects.nonclient_metrics();
		const auto wanted = call[1] ? std::optional(rect_at(call, call[1])) : std::nullopt;
		const auto scratch = process.lend_memory(4096);
		const struct Lent {
			NativeProcess &process;
			uint64_t memory;
			~Lent()
			{
				// Fails only for a process that is gone, and its memory with it.
				try {
					process.return_memory(memory);
				} catch (...) {
				}
			}
		} lent{process, scratch};
		for (size_t index = 0; index < metrics.monitor_count(); ++index) {
			const auto area = metrics.monitor(index).area;
			if (wanted && (wanted->left >= area.right || wanted->right <= area.left || wanted->top >= area.bottom || wanted->bottom <= area.top))
				continue;
			const int32_t sides[4] = {area.left, area.top, area.right, area.bottom};
			process.write_memory(scratch, {reinterpret_cast<const uint8_t *>(sides), sizeof sides});
			const uint64_t arguments[] = {handle_of(index), call[0], scratch, call[3]};
			const auto result = invoke(call[2], arguments);
			if (result.stop != NativeStop::returned)
				throw result;
			if (!uint32_t(result.value)) {
				call.ret(0);
				return;
			}
		}
		call.ret(1);
	});
	// MONITORINFO, or MONITORINFOEX with the device name in the caller's character width.
	for (const bool wide : {true, false})
		registry.add(wide ? "GetMonitorInfoW" : "GetMonitorInfoA", 2, [this, wide](ApiCall &call) {
			const auto &metrics = objects.nonclient_metrics();
			if (!call[0] || call[0] > handle_of(metrics.other_count)) {
				call.fail(1461);
				return;
			}
			const uint32_t size = call.load<uint32_t>(call[1]);
			if (size != 40 && size != (wide ? 104 : 72)) {
				call.fail(87);
				return;
			}
			std::vector<uint8_t> bytes(size);
			const auto [area, work, dpi] = metrics.monitor(size_t(call[0] - 1));
			const int32_t values[10] = {int32_t(size), area.left, area.top, area.right, area.bottom, work.left, work.top, work.right, work.bottom,
				call[0] == handle_of(0)};
			std::memcpy(bytes.data(), values, 40);
			if (size > 40) {
				const auto device = display_name(size_t(call[0] - 1));
				for (size_t index = 0; index < device.size(); ++index)
					bytes[40 + index * (wide ? 2 : 1)] = uint8_t(device[index]);
			}
			call.write(call[1], bytes);
			call.ret(1);
		});
	// A point is one pixel, passed as one 64-bit argument.
	registry.add("MonitorFromPoint", 2, [this](ApiCall &call) {
		const int32_t x = int32_t(call[0]), y = int32_t(call[0] >> 32);
		call.ret(monitor_from(objects.nonclient_metrics(), {x, y, x, y}, call.u32(1)));
	});
	registry.add("MonitorFromRect", 2, [this](ApiCall &call) {
		call.ret(monitor_from(objects.nonclient_metrics(), rect_at(call, call[0]), call.u32(1)));
	});
	// A minimized window is on the monitor it goes back to, and a window that is gone on none.
	registry.add("MonitorFromWindow", 2, [this](ApiCall &call) {
		const auto *window = std::as_const(objects).window(objects.window_root(call[0]));
		if (!window)
			call.ret(call.u32(1) ? handle_of(0) : 0);
		else
			call.ret(monitor_from(objects.nonclient_metrics(), window->style & 0x20000000U ? window->restore : window->outer, call.u32(1)));
	});
}

}
