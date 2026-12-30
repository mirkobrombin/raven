#include "windows.h"
#include "nt/text.h"

#include <algorithm>
#include <cmath>
#include <numbers>

// The pens as Wintab tells of them: samples in the queue of a context, which wintab32.dll reads (raven_tablet.h).

namespace raven {

namespace {

// The messages of Wintab, counted from the base a context names.
constexpr uint32_t packet_message = 0, proximity_message = 5, cursor_message = 7;
constexpr size_t longest_queue = 10000;

// The directions of a pen from how far it leans to the right and towards the user, in degrees.
void aim(RavenTabletSample &sample, const PenState &state)
{
	constexpr double degree = std::numbers::pi / 180;
	const auto lean = [](int32_t angle) { return std::tan(std::clamp(angle, -89, 89) * degree); };
	const double across = lean(state.tilt_x), down = lean(state.tilt_y), slope = std::hypot(across, down);
	sample.altitude = 900;
	if (state.measures & PenState::has_tilt && slope > 0) {
		sample.altitude = int32_t(std::lround(900 - std::atan(slope) / degree * 10));
		sample.azimuth = int32_t(std::lround(std::atan2(across, -down) / degree * 10) + 3600) % 3600;
	}
	if (state.eraser)
		sample.altitude = -sample.altitude;
	if (state.measures & PenState::has_rotation)
		sample.twist = int32_t(state.rotation % 360 * 10);
}

}

// The place of a tablet among those that are there, which wintab32.dll counts them by.
uint32_t NativeWindows::tablet_index(uint32_t number) const
{
	const auto names = presentation.tablets ? presentation.tablets() : std::vector<std::string>();
	const auto end = names.begin() + ptrdiff_t(std::min<size_t>(number ? number - 1 : 0, names.size()));
	return uint32_t(std::count_if(names.begin(), end, [](const auto &name) { return !name.empty(); }));
}

void NativeWindows::pen_packet(const DesktopEvent &event, const PenState &before)
{
	const auto on = std::find_if(tablet_contexts.begin(), tablet_contexts.end(), [](const auto &context) { return context.flags & RAVEN_TABLET_ON; });
	const auto &now = pen.state;
	const auto tell = [this](const TabletContext &context, uint32_t message, uint64_t wparam, uint64_t lparam) {
		if (own_window(context.window) && messages.size() < longest_queue)
			post_message(context.window, context.base + message, wparam, lparam);
	};
	RavenTabletSample sample = tablet_last;
	if (const auto *source = std::as_const(objects).window(event.window); now.in_range && source) {
		const auto screen = objects.nonclient_metrics().virtual_screen();
		const auto steps = [](double pixels) { return int32_t(std::floor(pixels * RAVEN_TABLET_STEPS)); };
		sample.tablet = tablet_index(now.tablet);
		sample.x = steps(source->outer.left + now.x - screen.left);
		sample.y = (screen.bottom - screen.top) * RAVEN_TABLET_STEPS - 1 - steps(source->outer.top + now.y - screen.top);
		sample.azimuth = sample.twist = 0;
		aim(sample, now);
	}
	sample.cursor = now.in_range ? (now.eraser ? 2 : 1) : tablet_last.cursor;
	sample.away = !now.in_range;
	sample.buttons = now.in_range ? (now.contact ? 1u : 0u) | (now.buttons & 3) << 1 : 0;
	const bool measured = now.measures & PenState::has_pressure;
	sample.pressure = !now.contact ? 0 : measured ? uint32_t(uint64_t(std::min(now.pressure, 65535u)) * RAVEN_TABLET_PRESSURE / 65535) : RAVEN_TABLET_PRESSURE;
	sample.time = message_time();
	const auto last = std::exchange(tablet_last, sample);
	// The pen comes near the context that is on top now, and leaves the one that was.
	for (auto &context : tablet_contexts) {
		const bool near_it = now.in_range && on != tablet_contexts.end() && context.id == on->id;
		if (context.reached == near_it)
			continue;
		context.reached = near_it;
		tell(context, proximity_message, context.id, uint32_t(near_it) | uint32_t(now.in_range != before.in_range) << 16);
	}
	if (on == tablet_contexts.end() || (!now.in_range && !before.in_range))
		return;
	const bool changed = sample.buttons != last.buttons || sample.away != last.away || sample.cursor != last.cursor;
	if (!changed && !(on->flags & RAVEN_TABLET_MOVES))
		return;
	sample.serial = ++tablet_serial;
	tablet_samples.emplace_back(on->id, sample);
	if (tablet_samples.size() > RAVEN_TABLET_SAMPLES)
		tablet_samples.pop_front();
	if (on->flags & RAVEN_TABLET_CURSOR_MESSAGES && (sample.cursor != on->cursor || sample.tablet != on->tablet))
		tell(*on, cursor_message, sample.serial, on->id);
	on->cursor = sample.cursor;
	on->tablet = sample.tablet;
	if (on->flags & RAVEN_TABLET_MESSAGES)
		tell(*on, packet_message, sample.serial, on->id);
}

void NativeWindows::register_wintab_api(ApiRegistry &registry)
{
	registry.add("RavenTabletName", 2, [this](ApiCall &call) {
		auto left = call.u32(0);
		for (const auto &name : presentation.tablets ? presentation.tablets() : std::vector<std::string>()) {
			if (name.empty() || left--)
				continue;
			std::vector<uint8_t> bytes(RAVEN_TABLET_NAME * 2, 0);
			const auto wide = from_utf8(name).substr(0, RAVEN_TABLET_NAME - 1);
			std::memcpy(bytes.data(), wide.data(), wide.size() * 2);
			call.write(call[1], bytes);
			call.ret(1);
			return;
		}
		call.ret(0);
	});
	registry.add("RavenTabletWatch", 4, [this](ApiCall &call) {
		const auto id = call.u32(0), flags = call.u32(3);
		auto at = std::find_if(tablet_contexts.begin(), tablet_contexts.end(), [id](const auto &context) { return context.id == id; });
		TabletContext context{id};
		const bool known = at != tablet_contexts.end();
		if (known)
			context = *at;
		context.window = call[1];
		context.base = call.u32(2);
		context.flags = flags;
		if (!flags) {
			if (known)
				tablet_contexts.erase(at);
			std::erase_if(tablet_samples, [id](const auto &item) { return item.first == id; });
		} else if (known && !(flags & (RAVEN_TABLET_TOP | RAVEN_TABLET_BOTTOM)))
			*at = context;
		else {
			if (known)
				tablet_contexts.erase(at);
			tablet_contexts.insert(flags & RAVEN_TABLET_BOTTOM ? tablet_contexts.end() : tablet_contexts.begin(), context);
		}
		call.ret(1);
	});
	registry.add("RavenTabletRead", 4, [this](ApiCall &call) {
		const auto id = call.u32(0), after = call.u32(1), room = call.u32(3);
		uint32_t count = 0;
		for (auto item = tablet_samples.begin(); item != tablet_samples.end() && count < room; ++item)
			if (item->first == id && item->second.serial > after)
				call.store<RavenTabletSample>(call[2] + uint64_t(count++) * sizeof(RavenTabletSample), item->second);
		call.ret(count);
	});
}

}
