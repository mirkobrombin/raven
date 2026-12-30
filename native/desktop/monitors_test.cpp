#include "nt/providers.h"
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

// A host with three monitors that moves a window to the second one, and is asked to show another full screen on the third.
int main(int argc, char **argv)
{
	try {
		check(argc == 3, "bootstrap and monitors fixture required");
		std::ifstream file(argv[2], std::ios::binary | std::ios::ate);
		check(bool(file) && file.tellg() > 0, "cannot read monitors fixture");
		std::vector<uint8_t> bytes(size_t(file.tellg()));
		file.seekg(0);
		check(bool(file.read(reinterpret_cast<char *>(bytes.data()), std::streamsize(bytes.size()))), "short monitors fixture");
		raven::ModuleSet modules;
		auto &entry = modules.add("monitors.exe", bytes);
		std::map<uint64_t, std::string> titles;
		std::map<uint64_t, std::pair<int32_t, int32_t>> places;
		std::vector<raven::DesktopEvent> events;
		uint64_t filled = 0;
		raven::DesktopPresentation presentation;
		presentation.present = [&](uint64_t handle, std::string_view title, uint32_t, uint32_t, std::span<const uint8_t>) {
			if (titles.emplace(handle, title).second && title == "moved")
				events.push_back({handle, 0, 0, 0, raven::DesktopEventKind::moved, 1280, 0});
		};
		presentation.remove = [](uint64_t) {};
		presentation.screen_size = [] { return std::optional<std::pair<int32_t, int32_t>>{{1280, 720}}; };
		presentation.other_screens = [] { return std::vector<std::array<int32_t, 4>>{{1280, 0, 3200, 1080}, {-800, 100, 0, 700}}; };
		presentation.maximize = [](uint64_t, bool) {};
		presentation.full_screen_on = [&](uint64_t handle, int32_t x, int32_t y) { places[handle] = {x, y}; };
		presentation.full_screen = [&](uint64_t handle, bool wanted) {
			if (wanted)
				filled = handle;
		};
		presentation.poll = [&](std::chrono::milliseconds) { return std::exchange(events, {}); };
		const auto result = raven::run_native_process(modules, entry, argv[1], std::chrono::seconds(15), {}, {}, presentation);
		if (result.stop != raven::NativeStop::returned || result.value)
			std::cerr << "fixture returned " << result.value << '\n';
		check(result.stop == raven::NativeStop::returned && !result.value, "monitors fixture failed");
		check(titles[filled] == "full" && places[filled] == std::pair<int32_t, int32_t>{-800, 100}, "the window does not fill the third monitor");
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		return 1;
	}
	return 0;
}
