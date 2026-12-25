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

// SetEnvironmentStrings(block): the variables of the block, "NAME=value" one after the other, take the place of all there are.
void set_environment(const Rare &rare, ApiCall &call, bool wide)
{
	std::vector<std::u16string> wanted, there;
	const auto take = [&](uint64_t at, bool letters) {
		std::vector<std::u16string> lines;
		while (at) {
			const auto wide_line = letters ? call.wide(at) : std::u16string();
			const auto narrow_line = letters ? std::string() : call.narrow(at);
			if (wide_line.empty() && narrow_line.empty())
				break;
			at += letters ? (wide_line.size() + 1) * 2 : narrow_line.size() + 1;
			lines.push_back(letters ? wide_line : from_ansi(narrow_line, system_ansi_page()));
		}
		return lines;
	};
	// A name may begin with the sign, as those of the current folders of drives do.
	const auto split = [](const std::u16string &line) { return line.find(u'=', 1); };
	const auto set = [&](const std::u16string &name, const std::u16string *value) {
		auto inner = call.with({0, 0});
		const auto lend = [&](const std::u16string &text) {
			std::vector<uint8_t> bytes((text.size() + 1) * 2, 0);
			std::memcpy(bytes.data(), text.data(), text.size() * 2);
			return inner.lend(std::move(bytes));
		};
		const uint64_t first = lend(name), second = value ? lend(*value) : 0;
		auto change = inner.with({first, second});
		rare.registry.handler("SetEnvironmentVariableW")(change);
	};
	wanted = take(call[0], wide);
	if (std::any_of(wanted.begin(), wanted.end(), [&](const auto &line) { return split(line) == std::u16string::npos; })) {
		call.fail(error_invalid_parameter);
		return;
	}
	const uint64_t block = rare.ask(call, "GetEnvironmentStringsW", {});
	there = take(block, true);
	rare.ask(call, "FreeEnvironmentStringsW", {block});
	for (const auto &line : there)
		if (split(line) != std::u16string::npos)
			set(line.substr(0, split(line)), nullptr);
	for (const auto &line : wanted) {
		const auto value = line.substr(split(line) + 1);
		set(line.substr(0, split(line)), &value);
	}
	call.ret(1);
}

/* ---- serial ports ---- */

constexpr uint32_t state_size = 28, config_size = 52, state_at = 8;

// COMMCONFIG: its size, its version, the state of the port, and the kind of the port, which is a serial one.
std::vector<uint8_t> configuration(const std::vector<uint8_t> &state)
{
	std::vector<uint8_t> bytes(config_size, 0);
	const auto put = [&](size_t at, uint32_t value) { std::memcpy(bytes.data() + at, &value, 4); };
	put(0, config_size);
	put(4, 1);
	std::copy(state.begin(), state.end(), bytes.begin() + state_at);
	put(state_at + state_size, 1);
	return bytes;
}

void give_configuration(ApiCall &call, const std::vector<uint8_t> &state)
{
	const bool fits = call.load<uint32_t>(call[2]) >= config_size;
	call.store<uint32_t>(call[2], config_size);
	if (!fits || !call[1]) {
		call.fail(error_insufficient_buffer);
		return;
	}
	call.write(call[1], configuration(state));
	call.ret(1);
}

void register_serial(const Rare &rare)
{
	rare.registry.add("GetCommConfig", 3, [rare](ApiCall &call) {
		if (!call[2]) {
			call.fail(error_invalid_parameter);
			return;
		}
		auto inner = call.with({call[0], 0});
		std::vector<uint8_t> state(state_size, 0);
		state[0] = state_size;
		const uint64_t lent = inner.lend(std::move(state));
		auto get = inner.with({call[0], lent});
		rare.registry.handler("GetCommState")(get);
		if (!get.result)
			return call.ret(0);
		const auto got = get.lent(lent);
		give_configuration(call, {got.begin(), got.begin() + state_size});
	});
	rare.registry.add("SetCommConfig", 3, [rare](ApiCall &call) { call.ret(rare.ask(call, "SetCommState", {call[0], call[1] + state_at})); });
	// What a port starts with: 1200 baud, eight bits and one stop bit.
	for (const auto *name : {"GetDefaultCommConfigA", "GetDefaultCommConfigW"})
		rare.registry.add(name, 3, [](ApiCall &call) {
			constexpr uint32_t baud = 1200, binary_and_lines = 0x1011;
			std::vector<uint8_t> state(state_size, 0);
			state[0] = state_size;
			std::memcpy(state.data() + 4, &baud, 4);
			std::memcpy(state.data() + 8, &binary_and_lines, 4);
			state[18] = 8;
			if (call[0] && call[2])
				give_configuration(call, state);
			else
				call.fail(error_invalid_parameter);
		});
	// Only an administrator changes it for every program.
	rare.refuse("SetDefaultCommConfigA", 3, error_access_denied);
	rare.refuse("SetDefaultCommConfigW", 3, error_access_denied);
	rare.refuse("CommConfigDialogA", 3, error_cancelled);
	rare.refuse("CommConfigDialogW", 3, error_cancelled);
}

/* ---- names and languages ---- */

std::u16string text_at(ApiCall &call, uint64_t address, bool wide) { return wide ? call.wide(address) : from_ansi(call.narrow(address), system_ansi_page()); }

// The name a machine has among others from its name on the network: the first part, in capitals, and no longer than fifteen letters.
void computer_name(ApiCall &call, bool wide)
{
	constexpr size_t longest = 15;
	if (!call[0] || !call[2]) {
		call.fail(error_invalid_parameter);
		return;
	}
	auto name = text_at(call, call[0], wide);
	name.resize(std::min({name.find(u'.'), name.size(), longest}));
	if (name.empty()) {
		call.fail(1210);  // ERROR_INVALID_COMPUTERNAME
		return;
	}
	for (auto &letter : name)
		letter = letter >= u'a' && letter <= u'z' ? char16_t(letter - 32) : letter;
	const uint32_t room = call.load<uint32_t>(call[2]);
	const bool fits = call[1] && room > name.size();
	call.store<uint32_t>(call[2], uint32_t(name.size()));
	if (!fits) {
		call.fail(234);  // ERROR_MORE_DATA
		return;
	}
	if (wide)
		call.put_wide(call[1], name, room);
	else
		call.put_narrow(call[1], to_utf8(name), room);
	call.ret(1);
}

// CheckNameLegalDOS8Dot3(name, its form in the old letters, size, has blanks, is legal).
void short_name(ApiCall &call, bool wide)
{
	if (!call[0] || !call[4]) {
		call.fail(error_invalid_parameter);
		return;
	}
	const auto name = text_at(call, call[0], wide);
	const auto dot = std::min(name.find(u'.'), name.size());
	const auto kept = [](char16_t letter) { return letter > u' ' && std::u16string_view(u"\"*+,./:;<=>?[\\]|").find(letter) == std::u16string_view::npos; };
	const bool blanks = name.find(u' ') != std::u16string::npos;
	const bool parts = dot && dot <= 8 && (dot == name.size() || (name.size() > dot + 1 && name.size() - dot <= 4));
	const bool letters = std::count_if(name.begin(), name.end(), [&](char16_t letter) { return letter != u' ' && !kept(letter); }) == (dot < name.size());
	if (call[1] && call.u32(2))
		call.put_narrow(call[1], to_ansi(name, system_ansi_page()), call.u32(2));
	// What is no such name is not told to have blanks or not.
	if (call[3] && parts && letters)
		call.store<uint32_t>(call[3], blanks);
	call.store<uint32_t>(call[4], parts && letters);
	call.ret(1);
}
