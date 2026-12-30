#include "windows.h"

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
			~Lent() { process.return_memory(memory); }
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
			const auto [area, work] = metrics.monitor(size_t(call[0] - 1));
			const int32_t values[10] = {int32_t(size), area.left, area.top, area.right, area.bottom, work.left, work.top, work.right, work.bottom,
				call[0] == handle_of(0)};
			std::memcpy(bytes.data(), values, 40);
			if (size > 40) {
				const auto device = "\\\\.\\DISPLAY" + std::to_string(call[0]);
				for (size_t index = 0; index < device.size(); ++index)
					bytes[40 + index * (wide ? 2 : 1)] = uint8_t(device[index]);
			}
			call.write(call[1], bytes);
			call.ret(1);
		});
}

}
