#pragma once

#include "cpu/native_cpu.h"
#include "pe/module_set.h"

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace raven {

// Functions of one of the runtime's own components that run in the program beside the host's: the component is loaded into the program
// with the first that is asked for.
class ComponentFunctions {
public:
	using Invoke = std::function<NativeResult(uint64_t, std::span<const uint64_t>)>;
	explicit ComponentFunctions(std::u16string library) : library(std::move(library)) {}

	// The address of one; 0 when the component is not there or has none of this name.
	uint64_t find(NativeProcess &process, ModuleSet &modules, const Invoke &invoke, std::string_view name)
	{
		if (!invoke)
			return 0;
		const auto text = process.lend_memory(4096);
		const auto call = [&](const char *function, const void *given, size_t size, std::vector<uint64_t> arguments) {
			process.write_memory(text, {static_cast<const uint8_t *>(given), size});
			return invoke(modules.resolve({"kernel32.dll", function, 0, false, 0}), arguments).value;
		};
		constexpr uint64_t system_folder = 0x800;
		if (!loaded)
			loaded = call("LoadLibraryExW", library.c_str(), (library.size() + 1) * 2, {text, 0, system_folder});
		const std::string wanted(name);
		const auto address = loaded ? call("GetProcAddress", wanted.c_str(), wanted.size() + 1, {loaded, text}) : 0;
		process.return_memory(text);
		return address;
	}

private:
	const std::u16string library;
	uint64_t loaded = 0;
};

}
