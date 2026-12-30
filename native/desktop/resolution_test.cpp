#include "nt/providers.h"
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

static void check(bool value, const char *message)
{
	if (!value)
		throw std::runtime_error(message);
}

// A host whose monitor has 1400x700 pixels at 175%: 800x400 for a program that knows nothing of the scale.
int main(int argc, char **argv)
{
	try {
		check(argc == 3, "bootstrap and resolution fixture required");
		std::ifstream file(argv[2], std::ios::binary | std::ios::ate);
		check(bool(file) && file.tellg() > 0, "cannot read resolution fixture");
		std::vector<uint8_t> bytes(size_t(file.tellg()));
		file.seekg(0);
		check(bool(file.read(reinterpret_cast<char *>(bytes.data()), std::streamsize(bytes.size()))), "short resolution fixture");
		raven::ModuleSet modules;
		auto &entry = modules.add("resolution.exe", bytes);
		bool real = false;
		raven::DesktopPresentation presentation;
		presentation.present = [](uint64_t, std::string_view, uint32_t, uint32_t, std::span<const uint8_t>) {};
		presentation.remove = [](uint64_t) {};
		presentation.screen_size = [&] { return std::optional(real ? std::pair{1400, 700} : std::pair{800, 400}); };
		presentation.resolution = [&](uint32_t awareness) {
			real = awareness != 0;
			return real ? 168U : 96U;
		};
		const auto result = raven::run_native_process(modules, entry, argv[1], std::chrono::seconds(15), {}, {}, presentation);
		if (result.stop != raven::NativeStop::returned || result.value)
			std::cerr << "fixture returned " << result.value << '\n';
		check(result.stop == raven::NativeStop::returned && !result.value, "resolution fixture failed");
		check(real, "the program does not draw for the pixels of the monitor");
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		return 1;
	}
	return 0;
}
