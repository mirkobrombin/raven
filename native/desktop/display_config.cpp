#include "display_config.h"
#include "nt/gpu_share.h"
#include "nt/text.h"

#include <cstring>
#include <vector>

namespace raven {

namespace {

constexpr uint32_t error_access_denied = 5, error_generic = 31, error_not_supported = 50, error_invalid_parameter = 87, error_insufficient_buffer = 122;
constexpr uint32_t source_id = 0, target_id = 0;
// Which paths a query wants, and what else its flags may say.
constexpr uint32_t all_paths = 1, only_active_paths = 2, database_current = 4, query_flags = 0x77;
// DISPLAYCONFIG_PATH_INFO, DISPLAYCONFIG_MODE_INFO and the two modes the one path has: the source's and the target's.
constexpr size_t path_size = 72, mode_size = 64;
constexpr uint32_t path_count = 1, mode_count = 2, source_mode = 0, target_mode = 1;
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

Record display_path()
{
	Record path(path_size);
	constexpr size_t target = 20;
	constexpr uint32_t in_use = 1, active = 1, identity = 1, unscaled = 1;
	path.put64(0, gpu_adapter_luid);
	path.put32(8, source_id);
	path.put32(12, source_mode);
	path.put32(16, in_use);
	path.put64(target, gpu_adapter_luid);
	path.put32(target + 8, target_id);
	path.put32(target + 12, target_mode);
	path.put32(target + 16, output_other);
	path.put32(target + 20, identity);
	path.put32(target + 24, unscaled);
	path.put32(target + 28, refresh_rate);
	path.put32(target + 32, 1);
	path.put32(target + 36, progressive);
	path.put32(target + 40, 1);
	path.put32(target + 44, in_use);
	path.put32(target + 48, active);
	return path;
}

std::vector<uint8_t> display_modes(std::pair<uint32_t, uint32_t> size)
{
	Record modes(mode_size * mode_count);
	constexpr size_t target = target_mode * mode_size, content = 16;
	constexpr uint32_t is_source = 1, is_target = 2, pixels_32 = 4;
	modes.put32(0, is_source);
	modes.put32(4, source_id);
	modes.put64(8, gpu_adapter_luid);
	modes.put32(content, size.first);
	modes.put32(content + 4, size.second);
	modes.put32(content + 8, pixels_32);
	modes.put32(target, is_target);
	modes.put32(target + 4, target_id);
	modes.put64(target + 8, gpu_adapter_luid);
	modes.put_signal(target + content, size);
	return std::move(modes.bytes);
}

// What DisplayConfigGetDeviceInfo tells of the source, the target or the adapter, after the header the caller filled in: the structure's
// whole size and its bytes; nothing for a kind of information there is none of.
std::vector<uint8_t> device_information(uint32_t kind, std::pair<uint32_t, uint32_t> size)
{
	constexpr size_t header = 20;
	const auto record = [](size_t bytes, auto &&fill) {
		Record made(bytes);
		fill(made);
		return std::move(made.bytes);
	};
	switch (kind) {
	case 1:
		return record(84, [](Record &made) { made.put_text(header, u"\\\\.\\DISPLAY1"); });
	case 2:
		// The monitor's name comes from no EDID, so the flags say it is a friendly name given by force.
		return record(420, [](Record &made) {
			constexpr uint32_t friendly_name_forced = 2;
			made.put32(header, friendly_name_forced);
			made.put32(header + 4, output_other);
			made.put_text(header + 16, u"Raven Monitor");
			made.put_text(header + 144, u"\\\\?\\DISPLAY#RAVEN0000#0#{e6f07b5f-ee97-4a90-b076-33f57bf4eaa7}");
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

void register_display_config(ApiRegistry &registry, std::function<std::pair<uint32_t, uint32_t>()> screen)
{
	registry.add("GetDisplayConfigBufferSizes", 3, [](ApiCall &call) {
		if (!call[1] || !call[2] || !valid_query(call.u32(0))) {
			call.ret(error_invalid_parameter);
			return;
		}
		call.store<uint32_t>(call[1], path_count);
		call.store<uint32_t>(call[2], mode_count);
		call.ret(0);
	});
	registry.add("QueryDisplayConfig", 6, [screen](ApiCall &call) {
		// The topology is asked for with the stored configuration only, and there is one: the monitor by itself.
		const bool stored = call.u32(0) & database_current;
		if (!call[1] || !call[2] || !call[3] || !call[4] || !valid_query(call.u32(0)) || stored != (call[5] != 0)) {
			call.ret(error_invalid_parameter);
			return;
		}
		if (call.load<uint32_t>(call[1]) < path_count || call.load<uint32_t>(call[3]) < mode_count) {
			call.ret(error_insufficient_buffer);
			return;
		}
		call.write(call[2], display_path().bytes);
		call.write(call[4], display_modes(screen()));
		call.store<uint32_t>(call[1], path_count);
		call.store<uint32_t>(call[3], mode_count);
		constexpr uint32_t internal_only = 1;
		if (stored)
			call.store<uint32_t>(call[5], internal_only);
		call.ret(0);
	});
	registry.add("DisplayConfigGetDeviceInfo", 1, [screen](ApiCall &call) {
		constexpr size_t header = 20;
		if (!call[0] || call.load<uint32_t>(call[0] + 4) < header) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto bytes = device_information(call.load<uint32_t>(call[0]), screen());
		if (bytes.empty()) {
			call.ret(error_not_supported);
			return;
		}
		if (call.load<uint32_t>(call[0] + 4) < bytes.size()) {
			call.ret(error_invalid_parameter);
			return;
		}
		if (call.load<uint64_t>(call[0] + 8) != gpu_adapter_luid || call.load<uint32_t>(call[0] + 16) != 0) {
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
