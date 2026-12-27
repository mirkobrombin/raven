#pragma once

#include "nt/api.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace raven {

class DesktopObjects;
class ModuleSet;
class NativeProcess;
class NativeThreads;
class NativeWindows;

class OpenGLBridge {
public:
	OpenGLBridge(NativeProcess &process, ModuleSet &modules, DesktopObjects &objects, NativeWindows &windows);
	~OpenGLBridge();
	static bool enabled();
	// Whether RAVEN_NATIVE_OPENGL=1 asked for the bridge rather than leaving it the default.
	static bool requested();
	static bool served_api(std::string_view name);
	static std::span<const std::string_view> exports();
	// The argument words a 32-bit program passes to a call; UINT32_MAX for a name the bridge has no prototype of.
	static uint32_t words(std::string_view name);
	// What the bridge needs of the rest, before its calls are registered: running a guest function, and the drawing calls by name.
	void set_guest(std::function<NativeResult(uint64_t, std::span<const uint64_t>)> invoke,
		std::function<std::optional<std::pair<uint32_t, ApiHandler>>(std::string_view)> find_drawing);
	// The calls themselves are registered at the first look for one: they are thousands, and few programs draw with them.
	void register_api(ApiRegistry &registry, NativeThreads &threads);

private:
	void register_calls(ApiRegistry &registry);
	struct State;
	std::unique_ptr<State> state;
};

}
