#include "windows.h"
#include "nt/text.h"

#include <algorithm>
#include <cmath>
#include <cstring>

// What programs ask of a pen and of the graphics tablets.

namespace raven {

namespace {

constexpr uint32_t error_invalid_parameter = 87, error_datatype_mismatch = 1629, error_insufficient_buffer = 122;
constexpr uint32_t mouse_pointer = 1, type_pen_pointer = 3, device_external_pen = 2;
constexpr uint32_t full_pressure = 1024, device_pressure = 65535;
// A tablet's handle: its number after this.
constexpr uint64_t first_tablet = 0x00020000;

// Hundredths of a millimetre, which positions finer than a pixel are told in.
int32_t himetric(double pixels, uint32_t dpi)
{
	return int32_t(std::lround(pixels * 2540 / dpi));
}

// What a tablet reports, as its HID properties name them: a usage page and a usage with the range of the values.
struct Property {
	uint16_t page, usage;
	int32_t least, most;
	uint32_t unit;
};
constexpr uint32_t in_degrees = 0x14;
constexpr Property properties[] = {{1, 0x30, 0, 0, 0}, {1, 0x31, 0, 0, 0}, {0x0d, 0x30, 0, full_pressure, 0}, {0x0d, 0x3d, -90, 90, in_degrees},
	{0x0d, 0x3e, -90, 90, in_degrees}, {0x0d, 0x41, 0, 359, in_degrees}};

// POINTER_DEVICE_INFO: a tablet beside the screen, with a cursor for each end of its pen.
size_t device_size(ApiCall &call)
{
	return call.pointer_width() == 8 ? 1080 : 1064;
}

void write_device(ApiCall &call, uint64_t address, size_t number, const std::string &name)
{
	const size_t width = call.pointer_width();
	std::vector<uint8_t> bytes(device_size(call), 0);
	const auto put = [&bytes](size_t at, uint64_t value, size_t size) { std::memcpy(bytes.data() + at, &value, size); };
	put(width, first_tablet + number, width);
	put(2 * width, device_external_pen, 4);
	put(3 * width, 1, width);
	put(4 * width, 1, 4);
	put(4 * width + 4, 1, 2);
	const auto wide = from_utf8(name).substr(0, 519);
	std::memcpy(bytes.data() + 4 * width + 6, wide.data(), wide.size() * 2);
	call.write(address, bytes);
}

// A list whose length the second argument carries in and out: with no room given the call only tells how many there are.
template <typename Write> void write_list(ApiCall &call, uint32_t count, const Write &write)
{
	const auto room = call.load<uint32_t>(call[1]);
	call.store<uint32_t>(call[1], count);
	if (call[2] && room < count) {
		call.fail(error_insufficient_buffer);
		return;
	}
	for (uint32_t index = 0; call[2] && index < count; ++index)
		write(index);
	call.ret(1);
}

uint32_t pressure_of(const PenState &state)
{
	return uint32_t(uint64_t(std::min(state.pressure, device_pressure)) * full_pressure / device_pressure);
}

}

// What the messages of a pen told: those of the calling thread first, else the newest.
std::shared_ptr<NativeWindows::PenTrail> NativeWindows::pen_trail(uint32_t id) const
{
	const auto read = pen_read.find(environment.thread_id());
	if (read != pen_read.end() && read->second && read->second->back().id == id)
		return read->second;
	return pen_last && pen_last->back().id == id ? pen_last : nullptr;
}

// POINTER_INFO, followed by what POINTER_PEN_INFO adds to it when `whole`.
void NativeWindows::write_pen_info(ApiCall &call, uint64_t address, const PenSample &sample, size_t history, bool whole)
{
	const size_t width = call.pointer_width(), points = 16 + 2 * width, size = width == 8 ? 96 : 88;
	std::vector<uint8_t> bytes(size + (whole ? 24 : 0), 0);
	const auto put = [&bytes](size_t at, const auto &value) { std::memcpy(bytes.data() + at, &value, sizeof value); };
	put(0, type_pen_pointer);
	put(4, sample.id);
	put(8, sample.frame);
	put(12, sample.flags);
	const uint64_t handles[] = {first_tablet + sample.state.tablet, sample.target};
	for (size_t index = 0; index < 2; ++index)
		std::memcpy(bytes.data() + 16 + index * width, &handles[index], width);
	const uint32_t dpi = objects.nonclient_metrics().dpi;
	const int32_t place[] = {int32_t(std::floor(sample.x)), int32_t(std::floor(sample.y)), himetric(sample.x, dpi), himetric(sample.y, dpi)};
	put(points, place);
	put(points + 16, place);
	put(points + 32, sample.time);
	put(points + 36, uint32_t(history));
	put(points + 44, sample.keys);
	put(points + 48, sample.counter);
	put(points + 56, sample.change);
	if (whole) {
		const auto &state = sample.state;
		const uint32_t measures = (state.measures & PenState::has_pressure ? 1 : 0) | (state.measures & PenState::has_rotation ? 2 : 0) |
			(state.measures & PenState::has_tilt ? 12 : 0);
		// PEN_FLAG_BARREL; the other end is PEN_FLAG_INVERTED while it is near, and PEN_FLAG_ERASER once it touches.
		const uint32_t flags = (state.buttons & 1) | (state.eraser ? state.contact ? 4 : 2 : 0);
		const uint32_t held[] = {flags, measures, pressure_of(state), state.rotation, uint32_t(state.tilt_x), uint32_t(state.tilt_y)};
		put(size, held);
	}
	call.write(address, bytes);
}

// The newest first.
void NativeWindows::write_pen_history(ApiCall &call, uint64_t address, const PenTrail &trail, size_t count, bool whole)
{
	if (!address)
		return;
	const size_t size = (call.pointer_width() == 8 ? 96 : 88) + (whole ? 24 : 0);
	for (size_t index = 0; index < std::min(count, trail.size()); ++index)
		write_pen_info(call, address + index * size, trail[trail.size() - 1 - index], trail.size(), whole);
}

// The number of the tablet whose handle the first argument is, or 0 after failing the call.
size_t NativeWindows::tablet_of(ApiCall &call) const
{
	const auto names = presentation.tablets ? presentation.tablets() : std::vector<std::string>();
	const auto number = call[0] - first_tablet;
	if (call[0] > first_tablet && number <= names.size() && !names[number - 1].empty())
		return size_t(number);
	call.fail(error_invalid_parameter);
	return 0;
}

void NativeWindows::register_pen_api(ApiRegistry &registry)
{
	const auto known = [this](ApiCall &call, std::shared_ptr<PenTrail> &trail) {
		trail = pen_trail(call.u32(0));
		if (trail && call[1])
			return true;
		call.fail(call.u32(0) == mouse_pointer ? error_datatype_mismatch : error_invalid_parameter);
		return false;
	};
	registry.add("GetPointerPenInfo", 2, [this, known](ApiCall &call) {
		std::shared_ptr<PenTrail> trail;
		if (!known(call, trail))
			return;
		write_pen_info(call, call[1], trail->back(), trail->size(), true);
		call.ret(1);
	});
	for (const bool history : {true, false})
		registry.add(history ? "GetPointerPenInfoHistory" : "GetPointerFramePenInfo", 3, [this, known, history](ApiCall &call) {
			std::shared_ptr<PenTrail> trail;
			if (!known(call, trail))
				return;
			const size_t count = history ? trail->size() : 1;
			write_pen_history(call, call[2], *trail, std::min<size_t>(call.load<uint32_t>(call[1]), count), true);
			call.store<uint32_t>(call[1], uint32_t(count));
			call.ret(1);
		});
	registry.add("GetPointerFramePenInfoHistory", 4, [this, known](ApiCall &call) {
		std::shared_ptr<PenTrail> trail;
		if (!known(call, trail))
			return;
		write_pen_history(call, call[3], *trail, call.load<uint32_t>(call[2]) ? call.load<uint32_t>(call[1]) : 0, true);
		call.store<uint32_t>(call[1], uint32_t(trail->size()));
		call.store<uint32_t>(call[2], 1);
		call.ret(1);
	});
	// The values of the properties asked for, for each step of the history from the newest.
	registry.add("GetRawPointerDeviceData", 5, [this](ApiCall &call) {
		const auto trail = pen_trail(call.u32(0));
		const auto steps = call.u32(1), asked = call.u32(2);
		if (!trail || steps > trail->size() || !asked || asked > std::size(properties) || !call[3] || !call[4]) {
			call.fail(error_invalid_parameter);
			return;
		}
		const uint32_t dpi = objects.nonclient_metrics().dpi;
		for (uint32_t step = 0; step < steps; ++step)
			for (uint32_t index = 0; index < asked; ++index) {
				const auto &sample = (*trail)[trail->size() - 1 - step];
				const auto usage = call.load<uint32_t>(call[3] + index * 28 + 24);
				int32_t value = 0;
				switch (usage) {
				case 0x300001: value = himetric(sample.x, dpi); break;
				case 0x310001: value = himetric(sample.y, dpi); break;
				case 0x30000d: value = int32_t(pressure_of(sample.state)); break;
				case 0x3d000d: value = sample.state.tilt_x; break;
				case 0x3e000d: value = sample.state.tilt_y; break;
				case 0x41000d: value = int32_t(sample.state.rotation); break;
				default: break;
				}
				call.store<int32_t>(call[4] + (uint64_t(step) * asked + index) * 4, value);
			}
		call.ret(1);
	});
}

void NativeWindows::register_tablet_api(ApiRegistry &registry)
{
	registry.add("GetPointerDevices", 2, [this](ApiCall &call) {
		if (!call[0]) {
			call.fail(error_invalid_parameter);
			return;
		}
		const auto names = presentation.tablets ? presentation.tablets() : std::vector<std::string>();
		const auto present = uint32_t(std::count_if(names.begin(), names.end(), [](const auto &name) { return !name.empty(); }));
		const auto room = call.load<uint32_t>(call[0]);
		call.store<uint32_t>(call[0], present);
		if (call[1] && room < present) {
			call.fail(error_insufficient_buffer);
			return;
		}
		uint32_t written = 0;
		for (size_t index = 0; call[1] && index < names.size(); ++index)
			if (!names[index].empty())
				write_device(call, call[1] + written++ * device_size(call), index + 1, names[index]);
		call.ret(1);
	});
	registry.add("GetPointerDevice", 2, [this](ApiCall &call) {
		if (const auto number = tablet_of(call)) {
			write_device(call, call[1], number, presentation.tablets()[number - 1]);
			call.ret(1);
		}
	});
	// The tablet stands for all the screens, in hundredths of a millimetre, as ptHimetricLocation counts.
	registry.add("GetPointerDeviceRects", 3, [this](ApiCall &call) {
		if (!tablet_of(call))
			return;
		const auto &metrics = objects.nonclient_metrics();
		const auto screen = metrics.virtual_screen();
		const int32_t shown[] = {screen.left, screen.top, screen.right, screen.bottom};
		for (size_t side = 0; side < 4; ++side) {
			call.store<int32_t>(call[1] + side * 4, himetric(shown[side], metrics.dpi));
			call.store<int32_t>(call[2] + side * 4, shown[side]);
		}
		call.ret(1);
	});
	registry.add("GetPointerDeviceCursors", 3, [this](ApiCall &call) {
		if (tablet_of(call))
			write_list(call, 2, [&call](uint32_t index) {
				call.store<uint32_t>(call[2] + index * 8, index + 1);
				call.store<uint32_t>(call[2] + index * 8 + 4, index + 1);
			});
	});
	registry.add("GetPointerDeviceProperties", 3, [this](ApiCall &call) {
		if (!tablet_of(call))
			return;
		const auto &metrics = objects.nonclient_metrics();
		const auto screen = metrics.virtual_screen();
		write_list(call, uint32_t(std::size(properties)), [&](uint32_t index) {
			const auto &property = properties[index];
			const bool across = property.usage == 0x30, place = property.page == 1;
			const int32_t least = place ? himetric(across ? screen.left : screen.top, metrics.dpi) : property.least;
			const int32_t most = place ? himetric(across ? screen.right : screen.bottom, metrics.dpi) : property.most;
			const uint32_t fields[] = {uint32_t(least), uint32_t(most), uint32_t(least), uint32_t(most), property.unit, 0,
				property.page | uint32_t(property.usage) << 16};
			for (size_t field = 0; field < std::size(fields); ++field)
				call.store<uint32_t>(call[2] + index * 28 + field * 4, fields[field]);
		});
	});
}

}
