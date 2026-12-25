#include "kernel_context.h"
#include "locales.h"
#include "text.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <cwctype>
#include <optional>

// Calls of kernel32 few programs make: other names and older or longer forms of the usual ones, and settings that have one answer here.

namespace raven {

namespace {

constexpr uint32_t error_access_denied = 5, error_no_more_files = 18, error_not_supported = 50, error_invalid_parameter = 87, error_call_not_implemented = 120,
	error_insufficient_buffer = 122, error_no_more_items = 259, error_cancelled = 1223, error_privilege_not_held = 1314;

struct Rare {
	ApiRegistry &registry;

	uint64_t ask(ApiCall &call, const char *name, std::vector<uint64_t> words) const
	{
		auto inner = call.with(std::move(words));
		registry.handler(name)(inner);
		return inner.result;
	}
	// Another name for a call, with the same words or the first of them.
	void alias(const char *name, uint32_t words, const char *target, size_t kept) const
	{
		registry.add(name, words, [self = *this, target, kept](ApiCall &call) {
			std::vector<uint64_t> first;
			for (size_t index = 0; index < kept; ++index)
				first.push_back(call[index]);
			call.ret(self.ask(call, target, std::move(first)));
		});
	}
	void answer(const char *name, uint32_t words, uint64_t value) const
	{
		registry.add(name, words, [value](ApiCall &call) { call.ret(value); });
	}
	void refuse(const char *name, uint32_t words, uint32_t error) const
	{
		registry.add(name, words, [error](ApiCall &call) { call.fail(error); });
	}
};

// A number of 64 bits, which a 32-bit program passes as two words.
uint64_t long_word(ApiCall &call, size_t at) { return call.pointer_width() == 4 ? call.u32(at) | uint64_t(call.u32(at + 1)) << 32 : call[at]; }

void register_names(const Rare &rare)
{
	for (const auto &[name, target, words] : {std::tuple{"lstrcat", "lstrcatA", 2U}, std::tuple{"lstrcmp", "lstrcmpA", 2U}, std::tuple{"lstrcmpi", "lstrcmpiA", 2U},
			std::tuple{"lstrcpy", "lstrcpyA", 2U}, std::tuple{"lstrcpyn", "lstrcpynA", 3U}, std::tuple{"lstrlen", "lstrlenA", 1U},
			std::tuple{"GetBinaryType", "GetBinaryTypeA", 2U}, std::tuple{"ReplaceFile", "ReplaceFileW", 6U}, std::tuple{"GetConsoleOriginalTitleA", "GetConsoleTitleA", 2U},
			std::tuple{"GetConsoleOriginalTitleW", "GetConsoleTitleW", 2U},
			std::tuple{"RestoreLastError", "SetLastError", 1U}, std::tuple{"GlobalFix", "GlobalLock", 1U}, std::tuple{"GlobalWire", "GlobalLock", 1U},
			std::tuple{"GlobalUnfix", "GlobalUnlock", 1U}, std::tuple{"GlobalUnWire", "GlobalUnlock", 1U}, std::tuple{"IsBadHugeReadPtr", "IsBadReadPtr", 2U},
			std::tuple{"IsBadHugeWritePtr", "IsBadWritePtr", 2U}, std::tuple{"FatalExit", "ExitProcess", 1U}, std::tuple{"CloseConsoleHandle", "CloseHandle", 1U}})
		rare.alias(name, words, target, words);
	// The memory of this machine is all of one node.
	rare.alias("CreateFileMappingNumaW", 7, "CreateFileMappingW", 6);
	rare.alias("MapViewOfFileExNuma", 7, "MapViewOfFileEx", 6);
	// FindFirstFileTransacted(name, level, data, search, filter, flags, transaction): there are no transactions to be in.
	rare.alias("FindFirstFileTransactedA", 7, "FindFirstFileExA", 6);
	rare.registry.add("CreateFileMappingFromApp", 6, [rare](ApiCall &call) {
		const uint64_t size = long_word(call, 3);
		call.ret(rare.ask(call, "CreateFileMappingW", {call[0], call[1], call[2], size >> 32, uint32_t(size), call[call.pointer_width() == 4 ? 5 : 4]}));
	});
	rare.registry.add("MapViewOfFileFromApp", 5, [rare](ApiCall &call) {
		const uint64_t offset = long_word(call, 2);
		call.ret(rare.ask(call, "MapViewOfFile", {call[0], call[1], offset >> 32, uint32_t(offset), call[call.pointer_width() == 4 ? 4 : 3]}));
	});
	// CreateProcessInternal(token, then the words of CreateProcess, and where a second token goes).
	for (const bool wide : {true, false})
		rare.registry.add(wide ? "CreateProcessInternalW" : "CreateProcessInternalA", 12, [rare, wide](ApiCall &call) {
			std::vector<uint64_t> words;
			for (size_t index = 1; index < 11; ++index)
				words.push_back(call[index]);
			call.ret(rare.ask(call, wide ? "CreateProcessW" : "CreateProcessA", std::move(words)));
		});
	// LoadModule(program, block): the command line is a length and its letters, and how to show it is behind another address.
	rare.registry.add("LoadModule", 2, [rare](ApiCall &call) {
		const size_t width = call.pointer_width();
		const uint64_t text = call.load_pointer(call[1] + width), shown = call.load_pointer(call[1] + width * 2);
		const auto length = text ? call.load<uint8_t>(text) : uint8_t(0);
		const auto tail = length ? call.read(text + 1, length) : std::vector<uint8_t>();
		std::string line = '"' + call.narrow(call[0]) + "\" " + std::string(tail.begin(), tail.end());
		auto inner = call.with({0, shown ? call.load<uint16_t>(shown + 2) : 1U});
		std::vector<uint8_t> bytes(line.begin(), line.end());
		bytes.push_back(0);
		call.ret(rare.ask(call, "WinExec", {inner.lend(std::move(bytes)), inner[1]}));
	});
	rare.registry.add("Toolhelp32ReadProcessMemory", 5, [rare](ApiCall &call) {
		constexpr uint32_t may_read = 0x10;
		const uint64_t process = rare.ask(call, "OpenProcess", {may_read, 0, call[0]});
		if (!process)
			return call.ret(0);
		const uint64_t done = rare.ask(call, "ReadProcessMemory", {process, call[1], call[2], call[3], call[4]});
		const uint32_t error = call.last_error();
		rare.ask(call, "CloseHandle", {process});
		call.set_last_error(error);
		call.ret(done);
	});
}
