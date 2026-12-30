#include "dpi_awareness.h"

#include "windows.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <span>
#include <string>

namespace raven {

namespace dpi_context {

std::optional<uint32_t> named(uint64_t given, uint32_t system_dpi)
{
	const auto high = uint32_t(given >> 32);
	auto context = uint32_t(given);
	if (high && high != UINT32_MAX)
		return std::nullopt;
	const std::array<uint32_t, 5> constants{unaware, at_resolution(system_dpi), per_monitor, per_monitor_second, unaware_drawn_scaled};
	if (int32_t(context) >= -5 && int32_t(context) <= -1)
		return constants[size_t(-1 - int32_t(context))];
	const uint32_t plain = context & ~of_process;
	if (std::find(constants.begin(), constants.end(), plain) != constants.end())
		return context;
	// A system aware context is for one of the scales a display can have: 100% to 500% in quarters.
	if (const uint32_t dots = plain >> 8; (plain & 0xff) == 0x11 && dots >= 96 && dots <= 480 && !(dots % 24))
		return context;
	return std::nullopt;
}

uint32_t awareness(uint32_t context) { return context & 3; }

uint32_t resolution(uint32_t context)
{
	return awareness(context) == 2 ? 0 : context >> 8 & 0x1ff;
}

bool usable(uint32_t context, uint32_t system_dpi) { return awareness(context) != 1 || resolution(context) == system_dpi; }

// The text of an element of a manifest, in small letters and without blanks around it.
static std::string element(std::string_view manifest, std::string_view name)
{
	for (size_t at = 0; (at = manifest.find(name, at)) != manifest.npos; at += name.size()) {
		const auto after = at + name.size();
		if (!at || (manifest[at - 1] != '<' && manifest[at - 1] != ':') || after >= manifest.size() || (manifest[after] != '>' && !std::isspace(uint8_t(manifest[after]))))
			continue;
		const auto begin = manifest.find('>', after), end = begin == manifest.npos ? begin : manifest.find('<', begin);
		if (end == manifest.npos)
			return {};
		std::string text;
		for (const char character : manifest.substr(begin + 1, end - begin - 1))
			if (!std::isspace(uint8_t(character)))
				text += char(std::tolower(uint8_t(character)));
		return text;
	}
	return {};
}

std::optional<uint32_t> of_manifest(std::string_view manifest)
{
	// The newer element lists the choices by preference, and the first one known counts; the older one is for systems without it.
	auto list = element(manifest, "dpiAwareness");
	const bool drawn_scaled = element(manifest, "gdiScaling") == "true";
	const uint32_t none = drawn_scaled ? unaware_drawn_scaled : unaware;
	for (size_t at = 0; at < list.size();) {
		const auto end = std::min(list.find(',', at), list.size());
		const auto choice = std::string_view(list).substr(at, end - at);
		if (choice == "permonitorv2")
			return per_monitor_second;
		if (choice == "permonitor")
			return per_monitor;
		if (choice == "system")
			return system_aware;
		if (choice == "unaware")
			return none;
		at = end + 1;
	}
	const auto older = element(manifest, "dpiAware");
	if (older == "true/pm" || older == "permonitor")
		return per_monitor;
	if (older == "true")
		return system_aware;
	if (older == "false" || drawn_scaled)
		return none;
	return std::nullopt;
}

}

// Where a thread's own context is among the words of its block that belong to user32.
uint64_t NativeWindows::thread_context_address() const
{
	return environment.teb() + (process.mode() == NativeMode::x86 ? 0x76c : 0x940);
}

uint32_t NativeWindows::thread_context() const
{
	uint32_t context = 0;
	process.read_alone(thread_context_address(), &context, sizeof context);
	return context;
}

void NativeWindows::set_thread_context(uint32_t context)
{
	process.write_memory(thread_context_address(), std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(&context), sizeof context));
}

uint32_t NativeWindows::current_context() const
{
	const auto own = thread_context();
	return own ? own : process_context;
}

void NativeWindows::publish_process_context()
{
	const auto system = dpi_context::at_resolution(objects.nonclient_metrics().dpi);
	if (dpi_context::awareness(process_context) == 1)
		process_context = (process_context & dpi_context::of_process) | system;
	if (!screen_block)
		return;
	__atomic_store_n(reinterpret_cast<uint32_t *>(screen_block + system_context_at), system, __ATOMIC_RELEASE);
	const auto &metrics = objects.nonclient_metrics();
	bool same = true;
	for (size_t index = 0; index < metrics.monitor_count(); ++index)
		same = same && metrics.monitor(index).dpi == metrics.dpi;
	__atomic_store_n(reinterpret_cast<uint32_t *>(screen_block + window_dpi_at), same ? metrics.dpi : 0, __ATOMIC_RELEASE);
	__atomic_store_n(reinterpret_cast<uint32_t *>(screen_block + process_context_at), process_context, __ATOMIC_RELEASE);
}

void NativeWindows::take_resolution()
{
	const bool changed = objects.set_resolution(presentation.resolution ? presentation.resolution(dpi_context::awareness(process_context)) : 96);
	publish_process_context();
	refresh_screen(changed);
}

void NativeWindows::start_process_context(std::optional<uint32_t> asked)
{
	if (asked) {
		process_context = *asked;
		process_context_chosen = true;
	}
	take_resolution();
}

bool NativeWindows::choose_process_context(uint32_t context)
{
	if (process_context_chosen)
		return false;
	process_context = context;
	process_context_chosen = true;
	take_resolution();
	return true;
}

uint32_t NativeWindows::window_dpi(const DesktopWindow &window) const
{
	const auto &metrics = objects.nonclient_metrics();
	if (dpi_context::awareness(process_context) != 2)
		return metrics.dpi;
	const auto *root = &window;
	while (const auto *parent = root->parent ? std::as_const(objects).window(root->parent) : nullptr)
		root = parent;
	return root->dpi ? root->dpi : metrics.dpi;
}

DesktopMetrics NativeWindows::metrics_of(const DesktopWindow &window) const
{
	auto metrics = objects.nonclient_metrics();
	if (window.scaled_frame || window.dpi_context == dpi_context::per_monitor_second)
		metrics.dpi = window_dpi(window);
	return metrics;
}

void NativeWindows::rescale_window(uint64_t handle, uint32_t dpi, DesktopRect place)
{
	constexpr uint32_t dpi_changed = 0x2e0, before_parent = 0x2e2, after_parent = 0x2e3, scaled_size = 0x2e4;
	auto *window = objects.window(handle);
	if (!window || rescaling)
		return;
	const bool second = window->dpi_context == dpi_context::per_monitor_second;
	const struct Rescaling {
		uint64_t &of;
		~Rescaling() { of = 0; }
	} rescaled{rescaling};
	rescaling = handle;
	const auto scratch = process.lend_memory(4096);
	const struct Lent {
		NativeProcess &process;
		uint64_t address;
		~Lent() { process.return_memory(address); }
	} lent{process, scratch};
	const auto put = [&](std::span<const int32_t> values) {
		process.write_memory(scratch, std::span(reinterpret_cast<const uint8_t *>(values.data()), values.size_bytes()));
	};
	// The second version of the awareness lets the window choose a size that is not in proportion, and tells the windows in it too.
	if (second) {
		const int32_t size[2] = {place.right - place.left, place.bottom - place.top};
		put(size);
		if (send(handle, scaled_size, dpi, scratch)) {
			const auto chosen = process.read_memory(scratch, 8);
			int32_t values[2];
			std::memcpy(values, chosen.data(), 8);
			place.right = place.left + values[0];
			place.bottom = place.top + values[1];
		}
	}
	if (!(window = objects.window(handle)))
		return;
	window->dpi = dpi;
	const auto tell = [&](const auto &self, uint64_t parent, uint32_t message, bool first) -> void {
		for (const auto child : objects.child_windows(parent)) {
			if (first)
				send(child, message, 0, 0);
			self(self, child, message, first);
			if (!first)
				send(child, message, 0, 0);
		}
	};
	if (second)
		tell(tell, handle, before_parent, false);
	const int32_t suggested[4] = {place.left, place.top, place.right, place.bottom};
	put(suggested);
	send(handle, dpi_changed, dpi | dpi << 16, scratch);
	if (second)
		tell(tell, handle, after_parent, true);
	// Its frame has other sizes now, which the client area must follow also where the window kept its own.
	if (const auto *now = std::as_const(objects).window(handle))
		place_window(handle, now->outer, 0, 0x37);
	if (objects.window_visible(handle))
		tell_limits(handle);
}

void NativeWindows::follow_resolution(uint64_t handle, bool foreign)
{
	const auto *window = std::as_const(objects).window(handle);
	const auto &metrics = objects.nonclient_metrics();
	if (dpi_context::awareness(process_context) != 2 || rescaling || !window || window->parent || window->message_only ||
		window->style & 0x20000000U || !metrics.on_a_monitor(window->outer))
		return;
	const auto monitor = metrics.monitor(metrics.nearest_monitor(window->outer));
	const auto before = window_dpi(*window);
	if (monitor.dpi == before)
		return;
	if (foreign) {
		pending_events.push_back({handle, 0, 0, 0, DesktopEventKind::moved, monitor.area.left, monitor.area.top});
		queue_changed(window->thread, 0);
		return;
	}
	auto place = window->outer;
	place.right = place.left + int32_t(int64_t(place.right - place.left) * monitor.dpi / before);
	place.bottom = place.top + int32_t(int64_t(place.bottom - place.top) * monitor.dpi / before);
	rescale_window(handle, monitor.dpi, place);
}

uint32_t NativeWindows::context_of_new_window() const { return current_context() & ~dpi_context::of_process; }

NativeWindows::ContextScope::ContextScope(NativeWindows &windows, uint32_t context) : windows(windows)
{
	previous = windows.thread_context();
	changed = ((previous ? previous : windows.process_context) & ~dpi_context::of_process) != context;
	if (changed)
		windows.set_thread_context(context);
}

NativeWindows::ContextScope::~ContextScope()
{
	if (changed)
		windows.set_thread_context(previous);
}

void NativeWindows::register_dpi_awareness(ApiRegistry &registry)
{
	const auto given = [this](ApiCall &call, size_t index) {
		// A 32-bit program's constants are negative in its own words.
		const auto context = dpi_context::named(call.pointer_width() == 4 ? uint64_t(call.u32(index)) : call[index], objects.nonclient_metrics().dpi);
		if (!context)
			call.set_last_error(87);
		return context;
	};
	registry.add("IsValidDpiAwarenessContext", 1, [=](ApiCall &call) { call.ret(given(call, 0) ? 1 : 0); });
	registry.add("GetAwarenessFromDpiAwarenessContext", 1, [=](ApiCall &call) {
		const auto context = given(call, 0);
		call.ret(context ? dpi_context::awareness(*context) : UINT32_MAX);
	});
	registry.add("GetDpiFromDpiAwarenessContext", 1, [=](ApiCall &call) {
		const auto context = given(call, 0);
		call.ret(context ? dpi_context::resolution(*context) : 0);
	});
	registry.add("AreDpiAwarenessContextsEqual", 2, [=](ApiCall &call) {
		const auto first = given(call, 0), second = given(call, 1);
		call.ret(first && second && !((*first ^ *second) & ~dpi_context::of_process));
	});
	registry.add("GetThreadDpiAwarenessContext", 0, [this](ApiCall &call) { call.ret(current_context()); });
	registry.add("SetThreadDpiAwarenessContext", 1, [=, this](ApiCall &call) {
		const auto context = given(call, 0);
		if (!context || (!(*context & dpi_context::of_process) && !dpi_context::usable(*context, objects.nonclient_metrics().dpi))) {
			call.fail(87);
			return;
		}
		const auto previous = thread_context();
		set_thread_context(*context & dpi_context::of_process ? 0 : *context);
		call.ret(previous ? previous : process_context | dpi_context::of_process);
	});
	// Another process of the prefix is taken for one that never asked.
	const auto of_process = [this](uint64_t handle) {
		return !handle || uint32_t(handle) == UINT32_MAX ? current_context() : dpi_context::unaware;
	};
	registry.add("GetDpiAwarenessContextForProcess", 1, [=](ApiCall &call) { call.ret(of_process(call[0])); });
	registry.add("IsProcessDPIAware", 0, [this](ApiCall &call) { call.ret(dpi_context::awareness(current_context()) ? 1 : 0); });
	registry.add("GetProcessDpiAwarenessInternal", 2, [=](ApiCall &call) {
		if (!call[1]) {
			call.fail(87);
			return;
		}
		call.store<uint32_t>(call[1], dpi_context::awareness(of_process(call[0])));
		call.ret(1);
	});
	registry.add("GetProcessDpiAwareness", 2, [=](ApiCall &call) {
		if (!call[1]) {
			call.ret(0x80070057U);
			return;
		}
		call.store<uint32_t>(call[1], dpi_context::awareness(of_process(call[0])));
		call.ret(0);
	});
	// The process chooses once, by whichever of these functions comes first.
	registry.add("SetProcessDPIAware", 0, [this](ApiCall &call) {
		choose_process_context(dpi_context::system_aware);
		call.ret(1);
	});
	registry.add("SetProcessDpiAwarenessContext", 1, [=, this](ApiCall &call) {
		const auto context = given(call, 0);
		if (!context)
			call.fail(87);
		else if (!dpi_context::usable(*context, objects.nonclient_metrics().dpi) || !choose_process_context(*context))
			call.fail(5);
		else
			call.ret(1);
	});
	static constexpr std::array<uint32_t, 3> levels{dpi_context::unaware, dpi_context::system_aware, dpi_context::per_monitor};
	const auto choose_level = [this](uint32_t level) -> uint32_t {
		return level >= levels.size() ? 87 : choose_process_context(levels[level]) ? 0 : 5;
	};
	registry.add("SetProcessDpiAwarenessInternal", 1, [=](ApiCall &call) {
		if (const auto error = choose_level(call.u32(0)))
			call.fail(error);
		else
			call.ret(1);
	});
	registry.add("SetProcessDpiAwareness", 1, [=](ApiCall &call) {
		const auto error = choose_level(call.u32(0));
		if (error)
			call.set_last_error(error);
		call.ret(error ? 0x80070000U | error : 0);
	});
	registry.add("GetWindowDpiAwarenessContext", 1, [this](ApiCall &call) {
		if (const auto *window = std::as_const(objects).window(call[0]))
			call.ret(window->dpi_context);
		else if (foreign_window_size(call[0]))
			call.ret(dpi_context::unaware);
		else
			call.fail(1400);
	});
	registry.add("GetDpiForSystem", 0, [this](ApiCall &call) { call.ret(objects.nonclient_metrics().dpi); });
	registry.add("GetSystemDpiForProcess", 1, [this](ApiCall &call) { call.ret(objects.nonclient_metrics().dpi); });
	// A monitor has a resolution of its own for a program that draws for each; every other one draws at the same everywhere.
	const auto monitor_dpi = [this](uint64_t handle) {
		const auto &metrics = objects.nonclient_metrics();
		return handle && handle <= metrics.monitor_count() ? metrics.monitor(size_t(handle - 1)).dpi : 0;
	};
	registry.add("GetDpiForMonitor", 4, [=](ApiCall &call) {
		const auto dpi = monitor_dpi(call[0]);
		if (!call[2] || !call[3] || !dpi || call.u32(1) > 2) {
			call.ret(0x80070057U);
			return;
		}
		call.store<uint32_t>(call[2], dpi);
		call.store<uint32_t>(call[3], dpi);
		call.ret(0);
	});
	registry.add("GetDpiForMonitorInternal", 4, [=](ApiCall &call) {
		const auto dpi = monitor_dpi(call[0]);
		if (!call[2] || !call[3] || !dpi || call.u32(1) > 2) {
			call.fail(87);
			return;
		}
		call.store<uint32_t>(call[2], dpi);
		call.store<uint32_t>(call[3], dpi);
		call.ret(1);
	});
	registry.add("EnableNonClientDpiScaling", 1, [this](ApiCall &call) {
		auto *window = objects.window(call[0]);
		if (!window) {
			call.fail(1400);
			return;
		}
		window->scaled_frame = true;
		call.ret(1);
	});
	// The scale of a monitor in percent, which for 96 dots per inch is SCALE_100_PERCENT.
	const auto percent = [this](uint32_t dpi) { return ((dpi ? dpi : objects.nonclient_metrics().dpi) * 100 + 48) / 96; };
	registry.add("GetScaleFactorForMonitor", 2, [=](ApiCall &call) {
		if (!call[1]) {
			call.ret(0x80070057U);
			return;
		}
		call.store<uint32_t>(call[1], percent(monitor_dpi(call[0])));
		call.ret(0);
	});
	// The same for a kind of device, the primary display or one that is held in a hand: the scale itself is the answer.
	registry.add("GetScaleFactorForDevice", 1, [percent](ApiCall &call) { call.ret(percent(0)); });
	registry.add("GetDpiForWindow", 1, [this](ApiCall &call) {
		if (!call[0])
			call.fail(87);
		else if (const auto *window = std::as_const(objects).window(call[0]))
			call.ret(window_dpi(*window));
		else if (foreign_window_size(call[0]))
			call.ret(objects.nonclient_metrics().dpi);
		else
			call.fail(1400);
	});
}

}
