#include "display_config.h"
#include "nt/gpu_share.h"
#include "nt/text.h"

#include <cstring>
#include <string>
#include <vector>

namespace raven {

namespace {

constexpr uint32_t error_access_denied = 5, error_generic = 31, error_not_supported = 50, error_invalid_parameter = 87, error_insufficient_buffer = 122;
// Which paths a query wants, and what else its flags may say.
constexpr uint32_t all_paths = 1, only_active_paths = 2, database_current = 4, query_flags = 0x77;
// DISPLAYCONFIG_PATH_INFO, DISPLAYCONFIG_MODE_INFO and the two modes a path has: the source's and the target's. Source, target and
// path of a monitor have its number.
constexpr size_t path_size = 72, mode_size = 64;
constexpr uint32_t modes_each = 2;
constexpr uint32_t refresh_rate = 60, progressive = 1, output_other = UINT32_MAX;

class Record {
public:
	explicit Record(size_t size) : bytes(size) {}
	void put32(size_t at, uint32_t value) { std::memcpy(bytes.data() + at, &value, sizeof value); }
	void put64(size_t at, uint64_t value) { std::memcpy(bytes.data() + at, &value, sizeof value); }
	void put_text(size_t at, std::u16string_view text) { std::memcpy(bytes.data() + at, text.data(), text.size() * sizeof(char16_t)); }
	// DISPLAYCONFIG_VIDEO_SIGNAL_INFO of a signal without blanking.
	void put_signal(size_t at, std::pair<uint32_t, uint32_t> size)
	{
		put64(at, uint64_t(size.first) * size.second * refresh_rate);
		put32(at + 8, size.second * refresh_rate);
		put32(at + 12, 1);
		put32(at + 16, refresh_rate);
		put32(at + 20, 1);
		for (const size_t area : {24, 32}) {
			put32(at + area, size.first);
			put32(at + area + 4, size.second);
		}
		put32(at + 40, 255);
		put32(at + 44, progressive);
	}

	std::vector<uint8_t> bytes;
};

bool valid_query(uint32_t flags)
{
	const uint32_t wanted = flags & (all_paths | only_active_paths | database_current);
	return !(flags & ~query_flags) && (wanted == all_paths || wanted == only_active_paths || wanted == database_current);
}

std::pair<uint32_t, uint32_t> size_of(const DesktopRect &area)
{
	return {uint32_t(area.right - area.left), uint32_t(area.bottom - area.top)};
}

std::vector<uint8_t> display_path(uint32_t number)
{
	Record path(path_size);
	constexpr size_t target = 20;
	constexpr uint32_t in_use = 1, active = 1, identity = 1, unscaled = 1;
	path.put64(0, gpu_adapter_luid);
	path.put32(8, number);
	path.put32(12, number * modes_each);
	path.put32(16, in_use);
	path.put64(target, gpu_adapter_luid);
	path.put32(target + 8, number);
	path.put32(target + 12, number * modes_each + 1);
	path.put32(target + 16, output_other);
	path.put32(target + 20, identity);
	path.put32(target + 24, unscaled);
	path.put32(target + 28, refresh_rate);
	path.put32(target + 32, 1);
	path.put32(target + 36, progressive);
	path.put32(target + 40, 1);
	path.put32(target + 44, in_use);
	path.put32(target + 48, active);
	return std::move(path.bytes);
}

std::vector<uint8_t> display_modes(uint32_t number, const DesktopRect &area)
{
	Record modes(mode_size * modes_each);
	const auto size = size_of(area);
	constexpr size_t target = mode_size, content = 16;
	constexpr uint32_t is_source = 1, is_target = 2, pixels_32 = 4;
	modes.put32(0, is_source);
	modes.put32(4, number);
	modes.put64(8, gpu_adapter_luid);
	modes.put32(content, size.first);
	modes.put32(content + 4, size.second);
	modes.put32(content + 8, pixels_32);
	modes.put32(content + 12, uint32_t(area.left));
	modes.put32(content + 16, uint32_t(area.top));
	modes.put32(target, is_target);
	modes.put32(target + 4, number);
	modes.put64(target + 8, gpu_adapter_luid);
	modes.put_signal(target + content, size);
	return std::move(modes.bytes);
}

// What DisplayConfigGetDeviceInfo tells of the source, the target or the adapter, after the header the caller filled in: the structure's
// whole size and its bytes; nothing for a kind of information there is none of.
std::vector<uint8_t> device_information(uint32_t kind, uint32_t number, std::pair<uint32_t, uint32_t> size)
{
	constexpr size_t header = 20;
	const auto record = [](size_t bytes, auto &&fill) {
		Record made(bytes);
		fill(made);
		return std::move(made.bytes);
	};
	switch (kind) {
	case 1:
		return record(84, [&](Record &made) { made.put_text(header, u"\\\\.\\DISPLAY" + widen_ascii(std::to_string(number + 1))); });
	case 2:
		// The monitor's name comes from no EDID, so the flags say it is a friendly name given by force.
		return record(420, [&](Record &made) {
			constexpr uint32_t friendly_name_forced = 2;
			made.put32(header, friendly_name_forced);
			made.put32(header + 4, output_other);
			made.put_text(header + 16, u"Raven Monitor");
			made.put_text(header + 144, u"\\\\?\\DISPLAY#RAVEN0000#" + widen_ascii(std::to_string(number)) + u"#{e6f07b5f-ee97-4a90-b076-33f57bf4eaa7}");
		});
	case 3:
		return record(80, [&](Record &made) {
			made.put32(header, size.first);
			made.put32(header + 4, size.second);
			made.put_signal(32, size);
		});
	case 4:
		return record(276, [](Record &made) { made.put_text(header, u"\\\\?\\PCI#VEN_1AF4&DEV_1050#0#{5b45201d-f2f2-4f3b-85bb-30ff1f953599}"); });
	case 9:
		// No advanced color: 8 bits for each part of an RGB pixel.
		return record(32, [](Record &made) { made.put32(header + 8, 8); });
	case 11:
		// White is 80 nits, which the scale calls 1000.
		return record(24, [](Record &made) { made.put32(header, 1000); });
	default:
		return {};
	}
}

}

void register_display_config(ApiRegistry &registry, std::function<std::vector<DesktopRect>()> screens)
{
	registry.add("GetDisplayConfigBufferSizes", 3, [screens](ApiCall &call) {
		if (!call[1] || !call[2] || !valid_query(call.u32(0))) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto count = uint32_t(screens().size());
		call.store<uint32_t>(call[1], count);
		call.store<uint32_t>(call[2], count * modes_each);
		call.ret(0);
	});
	registry.add("QueryDisplayConfig", 6, [screens](ApiCall &call) {
		// The topology is asked for with the stored configuration only, and there is one: the monitor by itself, or the
		// desktop extended over all of them.
		const bool stored = call.u32(0) & database_current;
		if (!call[1] || !call[2] || !call[3] || !call[4] || !valid_query(call.u32(0)) || stored != (call[5] != 0)) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto areas = screens();
		const auto count = uint32_t(areas.size());
		if (call.load<uint32_t>(call[1]) < count || call.load<uint32_t>(call[3]) < count * modes_each) {
			call.ret(error_insufficient_buffer);
			return;
		}
		for (uint32_t number = 0; number < count; ++number) {
			call.write(call[2] + number * path_size, display_path(number));
			call.write(call[4] + number * modes_each * mode_size, display_modes(number, areas[number]));
		}
		call.store<uint32_t>(call[1], count);
		call.store<uint32_t>(call[3], count * modes_each);
		constexpr uint32_t internal_only = 1, extended = 4;
		if (stored)
			call.store<uint32_t>(call[5], count > 1 ? extended : internal_only);
		call.ret(0);
	});
	registry.add("DisplayConfigGetDeviceInfo", 1, [screens](ApiCall &call) {
		constexpr size_t header = 20;
		if (!call[0] || call.load<uint32_t>(call[0] + 4) < header) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto areas = screens();
		const auto number = call.load<uint32_t>(call[0] + 16);
		const auto bytes = device_information(call.load<uint32_t>(call[0]), number, size_of(areas[number < areas.size() ? number : 0]));
		if (bytes.empty()) {
			call.ret(error_not_supported);
			return;
		}
		if (call.load<uint32_t>(call[0] + 4) < bytes.size()) {
			call.ret(error_invalid_parameter);
			return;
		}
		if (call.load<uint64_t>(call[0] + 8) != gpu_adapter_luid || number >= areas.size()) {
			call.ret(error_generic);
			return;
		}
		call.write(call[0] + header, std::span(bytes).subspan(header));
		call.ret(0);
	});
	// The arrangement of the monitors is the host's: asking whether a change would do is answered, making one is not allowed.
	registry.add("SetDisplayConfig", 5, [](ApiCall &call) {
		constexpr uint32_t validate = 0x40;
		call.ret(call.u32(4) & validate ? 0 : error_access_denied);
	});
	registry.add("DisplayConfigSetDeviceInfo", 1, [](ApiCall &call) { call.ret(call[0] ? error_access_denied : error_invalid_parameter); });
}

}
