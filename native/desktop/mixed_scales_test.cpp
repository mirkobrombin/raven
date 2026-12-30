#include "nt/providers.h"
#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

static void check(bool value, const char *message)
{
	if (!value)
		throw std::runtime_error(message);
}

// A host with a monitor of 1280x720 pixels at 100% and one of 1400x700 at 175% to its right, on which it puts the program's window.
int main(int argc, char **argv)
{
	try {
		check(argc == 3 || argc == 4, "bootstrap and mixed scales fixture required, and `hidden` where it shows no window");
		std::ifstream file(argv[2], std::ios::binary | std::ios::ate);
		check(bool(file) && file.tellg() > 0, "cannot read mixed scales fixture");
		std::vector<uint8_t> bytes(size_t(file.tellg()));
		file.seekg(0);
		check(bool(file.read(reinterpret_cast<char *>(bytes.data()), std::streamsize(bytes.size()))), "short mixed scales fixture");
		raven::ModuleSet modules;
		auto &entry = modules.add("mixed-scales.exe", bytes);
		bool each = false;
		std::map<std::string, uint32_t> drawn;
		std::map<uint64_t, uint32_t> resolutions;
		std::vector<raven::DesktopEvent> events;
		raven::DesktopPresentation presentation;
		presentation.drawn_at = [&](uint64_t handle, uint32_t dpi) { resolutions[handle] = dpi; };
		presentation.present = [&](uint64_t handle, std::string_view title, uint32_t, uint32_t, std::span<const uint8_t>) {
			if (drawn.emplace(title, 0).second && title == "beside")
				events.push_back({handle, 0, 0, 0, raven::DesktopEventKind::moved, 1280, 0});
			drawn[std::string(title)] = std::max(drawn[std::string(title)], resolutions[handle]);
		};
		presentation.remove = [](uint64_t) {};
		presentation.screen_size = [] { return std::optional(std::pair{1280, 720}); };
		presentation.other_screens = [&] {
			return std::vector<std::array<int32_t, 4>>{each ? std::array<int32_t, 4>{1280, 0, 2680, 700} : std::array<int32_t, 4>{1280, 0, 2080, 400}};
		};
		presentation.resolution = [&](uint32_t awareness) {
			each = awareness == 2;
			return 96U;
		};
		presentation.resolutions = [&] { return std::vector<uint32_t>{96, each ? 168U : 96U}; };
		presentation.poll = [&](std::chrono::milliseconds) { return std::exchange(events, {}); };
		const auto result = raven::run_native_process(modules, entry, argv[1], std::chrono::seconds(25), {}, {}, presentation);
		if (result.stop != raven::NativeStop::returned || result.value)
			std::cerr << "fixture returned " << result.value << '\n';
		check(result.stop == raven::NativeStop::returned && !result.value, "mixed scales fixture failed");
		check(argc == 4 || (drawn["beside"] == 168 && drawn["full"] == 168), "the host is not told what the frames are drawn for");
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		return 1;
	}
	return 0;
}
