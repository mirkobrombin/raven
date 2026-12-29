#include "nt/providers.h"
#include <fstream>
#include <iostream>
#include <stdexcept>

static void check(bool value, const char *message)
{
	if (!value)
		throw std::runtime_error(message);
}

// The host hears of the sizes a window may take when the window is shown, and a window the host makes smaller than its least size keeps it.
int main(int argc, char **argv)
{
	try {
		check(argc == 3, "bootstrap and size limits fixture required");
		std::ifstream file(argv[2], std::ios::binary);
		const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
		check(!bytes.empty(), "cannot read size limits fixture");
		raven::ModuleSet modules;
		auto &entry = modules.add("size-limits.exe", bytes);
		uint64_t window = 0;
		std::array<int32_t, 4> told{};
		unsigned step = 0;
		raven::DesktopPresentation presentation;
		presentation.present = [&](uint64_t handle, std::string_view, uint32_t, uint32_t, std::span<const uint8_t>) { window = handle; };
		presentation.remove = [](uint64_t) {};
		presentation.limits = [&](uint64_t, std::array<int32_t, 4> sizes) { told = sizes; };
		presentation.poll = [&](std::chrono::milliseconds) {
			std::vector<raven::DesktopEvent> events;
			if (!window || !told[0])
				return events;
			if (step == 0)
				events.push_back({window, 0, 0, 0, raven::DesktopEventKind::resize, 100, 100});
			else if (step == 1)
				events.push_back({window, 0x10});
			++step;
			return events;
		};
		const auto result = raven::run_native_process(modules, entry, argv[1], std::chrono::seconds(20), {}, {}, presentation);
		if (result.stop != raven::NativeStop::returned || result.value)
			std::cerr << "fixture returned " << result.value << '\n';
		check(result.stop == raven::NativeStop::returned && !result.value, "a window did not keep to the sizes it may take");
		check(told == std::array<int32_t, 4>{320, 240, 700, 0}, "the host was not told the sizes the window may take");
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		return 1;
	}
	return 0;
}
