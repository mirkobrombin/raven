#include "dpi_awareness.h"

#include "windows.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>

namespace raven {

namespace dpi_context {

std::optional<uint32_t> named(uint64_t given)
{
	const auto high = uint32_t(given >> 32);
	auto context = uint32_t(given);
	if (high && high != UINT32_MAX)
		return std::nullopt;
	static constexpr std::array<uint32_t, 5> constants{unaware, system_aware, per_monitor, per_monitor_second, unaware_drawn_scaled};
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

bool usable(uint32_t context) { return awareness(context) != 1 || resolution(context) == system_resolution; }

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
	if (screen_block)
		__atomic_store_n(reinterpret_cast<uint32_t *>(screen_block + process_context_at), process_context, __ATOMIC_RELEASE);
}

void NativeWindows::start_process_context(std::optional<uint32_t> asked)
{
	if (asked) {
		process_context = *asked;
		process_context_chosen = true;
	}
	publish_process_context();
}

bool NativeWindows::choose_process_context(uint32_t context)
{
	if (process_context_chosen)
		return false;
	process_context = context;
	process_context_chosen = true;
	publish_process_context();
	return true;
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
