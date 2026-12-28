#pragma once

#include "environment.h"
#include "desktop/presentation.h"
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <optional>

namespace raven {

class NativePrefix;
class NativeRegistry;

// Original name-only PE64 modules for implemented environment and loader handlers.
std::vector<uint8_t> environment_provider(std::string_view name, uint64_t base);
std::vector<uint8_t> runtime_provider(std::string_view name, uint64_t base,
	std::span<const std::string_view> exports, bool x86 = false,
	std::span<const std::string_view> data_exports = {},
	std::span<const std::pair<std::string_view, uint16_t>> ordinal_exports = {},
	// Gives hot kernel32 services guest-side fast paths; their slow-path trap sits at a fixed offset inside the stub.
	bool fast_paths = false);
// A provider made for one base, moved to another, so it is made once even though its size decides where it goes. Its code and tables are
// relative to the image: only the header names the base, and in a 32-bit one each served export its own address.
std::vector<uint8_t> moved_provider(std::vector<uint8_t> bytes, uint64_t base);
// A provider to make: its name in the set, what makes its code, and what is left to do on its module. Both run beside those of the other
// providers, so they read the set and change nothing but their own. One the set has already is only finished.
struct ProviderMaking {
	std::string key;
	std::function<std::vector<uint8_t>()> code;
	std::function<void(PEModule &)> finish;
	std::string_view preferred = {};
	PEModule *present = nullptr;
};
// Makes the providers in parallel and adds them to the set. Place gives one of so many bytes its address, clear of the set's modules and
// of the ranges, each from its start to its end, given to those before it.
using TakenRanges = std::span<const std::pair<uint64_t, uint64_t>>;
void make_providers(ModuleSet &modules, std::vector<ProviderMaking> makings,
	const std::function<uint64_t(uint32_t size, std::string_view preferred, TakenRanges taken)> &place);
// The API traps of a process still to be made, from its images' own bytes: each is an INT3, which a RET follows when the call returns
// through it.
class ImageTraps {
public:
	explicit ImageTraps(std::span<LoadedImage *const> images);
	NativeProcess::ApiTrap at(uint64_t address) const;

private:
	std::map<uint64_t, std::span<const uint8_t>> spans;
};
// Where the breakpoint of a 64-bit provider export sits inside its stub: past the guest-side path of a fast or served stub, at its start
// otherwise.
size_t fast_stub_trap_offset(std::string_view module, std::string_view name);
// The breakpoint a 64-bit provider export ends in when the runtime serves it: behind a guest-side prelude when the export has one.
uint64_t api_trap_address(const PEModule &provider, std::string_view module, std::string_view name, uint32_t address);
// The argument words of a 32-bit export the runtime answers while the program waits in its stub (see raven_served_calls32), if it is one:
// its handler calls nothing back, does not block and needs no register of the program.
std::optional<uint32_t> served_words32(std::string_view module, std::string_view name);
// The breakpoint of a 32-bit provider export: behind its stub when the runtime serves it, at its start otherwise.
uint64_t api_trap_address32(const PEModule &provider, uint32_t address);
// Runs a PE32 process in host compatibility mode; only the API providers listed in x86_process.cpp exist so far.
// A source of libraries shipped beside the program lets a program import them statically: they are loaded with it, and their entry points run
// before the program's.
NativeResult run_native_process_x86(ModuleSet &modules, PEModule &entry,
	const std::string &bootstrap, std::chrono::milliseconds timeout, std::optional<NativeLaunch> launch = {},
	DesktopPresentation presentation = {},
	std::function<std::optional<ModuleBytes>(std::string_view)> source = {});
NativeResult run_native_process(ModuleSet &modules, PEModule &entry,
	const std::string &bootstrap, std::chrono::milliseconds timeout,
	std::function<std::optional<ModuleBytes>(std::string_view)> source = {},
	std::function<void(std::span<const uint8_t>)> debug = {}, DesktopPresentation presentation = {},
	std::optional<NativeLaunch> launch = {});
// A runtime that ends with the one process it runs says so before it runs it: what the process leaves is then not freed block by block
// once the guest ended, as the kernel takes it back whole, and in a start forked from a warm host freeing would first copy every page it
// shares with the host. releasing_memory() tells the runtime's operator delete whether to free.
void end_with_process();
bool releasing_memory();
// Declared last by what runs a guest process, it is the first thing done as that ends: from then on nothing is freed.
struct ProcessEnding {
	~ProcessEnding();
};

// The prefix's registry as a process holds it. It stays when the process ends with the program: nothing of it is left to write, and
// freeing its thousands of keys only takes time.
using RegistryPlace = std::unique_ptr<NativeRegistry, void (*)(NativeRegistry *)>;
// Opens it on a thread of its own while the process is made, once the runtime's components are in the prefix: the registry registers the
// classes their lists name. It has to be there before the guest's process is started, which would be given the files being read.
std::future<RegistryPlace> open_registry(const NativePrefix &prefix, const std::string &bootstrap);

}
