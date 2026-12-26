#include "kernel_context.h"
#include "locales.h"
#include "text.h"

#include <algorithm>
#include <array>
#include <clocale>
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

void register_texts(const Rare &rare)
{
	rare.registry.add("FoldStringA", 5, [rare](ApiCall &call) {
		const int32_t length = call.i32(2), room = call.i32(4);
		if (!call[1] || !length || length < -1 || room < 0 || (room && !call[3])) {
			call.fail(error_invalid_parameter);
			return;
		}
		const auto bytes = length < 0 ? std::vector<uint8_t>() : call.read(call[1], uint32_t(length));
		auto text = from_ansi(length < 0 ? call.narrow(call[1]) : std::string(bytes.begin(), bytes.end()), system_ansi_page());
		if (length < 0)
			text += u'\0';
		const size_t most = text.size() * 4 + 4;
		auto inner = call.with({0});
		std::vector<uint8_t> source(text.size() * 2);
		std::memcpy(source.data(), text.data(), source.size());
		const uint64_t from = inner.lend(std::move(source)), to = inner.lend(std::vector<uint8_t>(most * 2));
		auto fold = inner.with({call[0], from, text.size(), to, most});
		rare.registry.handler("FoldStringW")(fold);
		if (!fold.result)
			return call.ret(0);
		std::u16string folded(size_t(fold.result), u'\0');
		std::memcpy(folded.data(), fold.lent(to).data(), folded.size() * 2);
		const auto narrow = to_ansi(folded, system_ansi_page());
		if (room && size_t(room) < narrow.size()) {
			call.fail(error_insufficient_buffer);
			return;
		}
		if (room)
			call.write(call[3], {reinterpret_cast<const uint8_t *>(narrow.data()), narrow.size()});
		call.ret(narrow.size());
	});
	// IdnToNameprepUnicode(flags, name, length, output, room): the letters names of machines are compared by.
	rare.registry.add("IdnToNameprepUnicode", 5, [](ApiCall &call) {
		const int32_t length = call.i32(2), room = call.i32(4);
		if (!call[1] || !length || length < -1 || room < 0 || (room && !call[3])) {
			call.fail(error_invalid_parameter);
			return;
		}
		std::u16string text;
		if (length < 0) {
			text = call.wide(call[1]) + u'\0';
		} else {
			const auto bytes = call.read(call[1], size_t(length) * 2);
			text.resize(size_t(length));
			std::memcpy(text.data(), bytes.data(), bytes.size());
		}
		// A name of plain letters stays as it is, capitals too.
		const bool plain = std::all_of(text.begin(), text.end(), [](char16_t letter) { return letter < 0x80; });
		if (!plain)
			for (auto &letter : text)
				letter = fold_case(letter);
		const auto made = plain ? std::optional(text) : normalize_unicode(text, true, true);
		if (!made) {
			call.fail(123);  // ERROR_INVALID_NAME
			return;
		}
		if (room && size_t(room) < made->size()) {
			call.fail(error_insufficient_buffer);
			return;
		}
		if (room)
			call.write(call[3], {reinterpret_cast<const uint8_t *>(made->data()), made->size() * 2});
		call.ret(made->size());
	});
	for (const bool wide : {true, false}) {
		rare.registry.add(wide ? "DnsHostnameToComputerNameW" : "DnsHostnameToComputerNameA", 3, [wide](ApiCall &call) { computer_name(call, wide); });
		rare.registry.add(wide ? "CheckNameLegalDOS8Dot3W" : "CheckNameLegalDOS8Dot3A", 5, [wide](ApiCall &call) { short_name(call, wide); });
		rare.registry.add(wide ? "SetEnvironmentStringsW" : "SetEnvironmentStringsA", 1, [rare, wide](ApiCall &call) { set_environment(rare, call, wide); });
	}
	// The name of the machine is the host's.
	for (const auto &[name, words] : {std::pair{"SetComputerNameA", 1U}, std::pair{"SetComputerNameW", 1U}, std::pair{"SetComputerNameExA", 2U}})
		rare.refuse(name, words, error_access_denied);
	rare.registry.add("GetVolumePathNamesForVolumeNameA", 4, [rare](ApiCall &call) {
		constexpr uint32_t most = 512;
		const auto name = from_ansi(call.narrow(call[0]), system_ansi_page());
		auto inner = call.with({0});
		std::vector<uint8_t> text((name.size() + 1) * 2, 0);
		std::memcpy(text.data(), name.data(), name.size() * 2);
		const uint64_t from = inner.lend(std::move(text)), to = inner.lend(std::vector<uint8_t>(most * 2)), size = inner.lend(std::vector<uint8_t>(4));
		auto ask = inner.with({from, to, most, size});
		rare.registry.handler("GetVolumePathNamesForVolumeNameW")(ask);
		if (!ask.result)
			return call.ret(0);
		uint32_t length;
		std::memcpy(&length, ask.lent(size).data(), 4);
		std::u16string paths(std::min(length, most), u'\0');
		std::memcpy(paths.data(), ask.lent(to).data(), paths.size() * 2);
		const auto narrow = to_ansi(paths, system_ansi_page());
		if (call[3])
			call.store<uint32_t>(call[3], uint32_t(narrow.size()));
		if (call.u32(2) < narrow.size()) {
			call.fail(234);
			return;
		}
		call.write(call[1], {reinterpret_cast<const uint8_t *>(narrow.data()), narrow.size()});
		call.ret(1);
	});
}

/* ---- the rules texts are sorted by ---- */

constexpr uint32_t sorting_version = 0x60502, compare_strings = 1, error_invalid_flags = 1004;

// NLSVERSIONINFO: its size and two versions; the longer form also has the place the rules are of and the identity of a sorting of its own.
void sorting_rules(ApiCall &call, uint64_t to, const Locale &place)
{
	constexpr uint32_t size = 12, long_size = 32;
	const uint32_t given = to ? call.load<uint32_t>(to) : 0;
	if (given != size && given != long_size) {
		call.fail(error_insufficient_buffer);
		return;
	}
	call.store<uint32_t>(to + 4, sorting_version);
	call.store<uint32_t>(to + 8, sorting_version);
	if (given == long_size) {
		constexpr std::array<uint8_t, 16> identity{1, 0, 0, 0, 0xee, 0x57, 0x5c, 0x1e, 0, 0xb4, 0xd0, 0, 0x0b, 0xb1, 0xe1, 0x1e};
		call.store<uint32_t>(to + 12, place.id);
		call.write(to + 16, identity);
	}
	call.ret(1);
}

// The place a name stands for; a language alone stands for its usual region, and no name for the user's.
std::optional<Locale> sorting_place(ApiCall &call, uint64_t name)
{
	if (!name)
		return user_locale();
	const auto found = find_locale(call.wide(name));
	if (!found || !found->neutral)
		return found;
	return find_locale(region_of(*found));
}

bool defined_letter(char32_t letter)
{
	const bool own_use = (letter >= 0xe000 && letter <= 0xf8ff) || letter >= 0xf0000, no_letter = (letter & 0xfffe) == 0xfffe || (letter >= 0xfdd0 && letter <= 0xfdef);
	return !own_use && !no_letter && (letter < 0xa0 || letter == 0xad || std::iswprint(wint_t(letter)));
}

void register_sorting(const Rare &rare)
{
	rare.registry.add("GetNLSVersionEx", 3, [](ApiCall &call) {
		const auto place = sorting_place(call, call[1]);
		if (call.u32(0) != compare_strings)
			call.fail(error_invalid_flags);
		else if (!place)
			call.fail(error_invalid_parameter);
		else
			sorting_rules(call, call[2], *place);
	});
	rare.registry.add("GetNLSVersion", 3, [](ApiCall &call) {
		const auto place = find_locale(call.u32(1));
		if (call.u32(0) != compare_strings)
			call.fail(error_invalid_flags);
		else if (!place)
			call.fail(error_invalid_parameter);
		else
			sorting_rules(call, call[2], *place);
	});
	// Answers the version there is when what was sorted by the version given is still in order.
	rare.registry.add("IsValidNLSVersion", 3, [](ApiCall &call) {
		if (call.u32(0) != compare_strings || !call[2] || !sorting_place(call, call[1])) {
			call.fail(error_invalid_parameter);
			return;
		}
		const uint32_t version = call.load<uint32_t>(call[2] + 4);
		call.ret(!version || version == sorting_version ? sorting_version : 0);
	});
	rare.registry.add("IsNLSDefinedString", 5, [](ApiCall &call) {
		const int32_t length = call.i32(4);
		if (call.u32(0) != compare_strings || call.u32(1) || !call[3] || length < -1) {
			call.fail(call.u32(0) != compare_strings || call.u32(1) ? error_invalid_flags : error_invalid_parameter);
			return;
		}
		std::u16string text;
		if (length < 0) {
			text = call.wide(call[3]);
		} else {
			const auto bytes = call.read(call[3], size_t(length) * 2);
			text.resize(size_t(length));
			std::memcpy(text.data(), bytes.data(), bytes.size());
		}
		// Makes the host know every letter, and not only those of its own language.
		static const bool unicode = std::setlocale(LC_CTYPE, "C.UTF-8") != nullptr;
		(void)unicode;
		for (size_t index = 0; index < text.size(); ++index) {
			char32_t letter = text[index];
			if ((letter & 0xfc00) == 0xd800 && index + 1 < text.size() && (text[index + 1] & 0xfc00) == 0xdc00)
				letter = 0x10000 + ((letter & 0x3ff) << 10) + (text[++index] & 0x3ff);
			if ((letter >= 0xd800 && letter < 0xe000) || !defined_letter(letter))
				return call.ret(0);
		}
		call.ret(1);
	});
	// FILEMUIINFO tells that a file holds what it says in its own language, with nothing beside it.
	rare.registry.add("GetFileMUIInfo", 4, [rare](ApiCall &call) {
		constexpr uint32_t size = 80, one_language = 1, error_no_file = 2;
		if (!call[1] || !call[3] || (call.u32(0) & ~0xfU)) {
			call.fail(error_invalid_parameter);
			return;
		}
		const uint32_t room = call.load<uint32_t>(call[3]);
		call.store<uint32_t>(call[3], size);
		if (!call[2] || room < size) {
			call.fail(error_insufficient_buffer);
			return;
		}
		if (call.load<uint32_t>(call[2]) != room) {
			call.fail(error_invalid_parameter);
			return;
		}
		if (uint32_t(rare.ask(call, "GetFileAttributesW", {call[1]})) == UINT32_MAX) {
			call.fail(error_no_file);
			return;
		}
		std::vector<uint8_t> told(size);
		std::memcpy(told.data(), &size, 4);
		told[4] = 1;  // the version
		told[8] = one_language;
		call.write(call[2], told);
		call.ret(1);
	});
	// Files here hold their languages themselves, none beside them.
	rare.registry.add("GetFileMUIPath", 7, [](ApiCall &call) {
		call.fail(call[1] && call[3] && call[5] && call[6] ? error_no_more_files : error_invalid_parameter);
	});
}

/* ---- consoles ---- */

void register_consoles(const Rare &rare)
{
	rare.registry.add("VerifyConsoleIoHandle", 1, [rare](ApiCall &call) {
		auto inner = call.with({0});
		auto mode = inner.with({call[0], inner.lend(std::vector<uint8_t>(4))});
		rare.registry.handler("GetConsoleMode")(mode);
		call.ret(mode.result != 0);
	});
	for (const bool wide : {true, false}) {
		rare.registry.add(wide ? "GetConsoleKeyboardLayoutNameW" : "GetConsoleKeyboardLayoutNameA", 1, [wide](ApiCall &call) {
			if (wide)
				call.put_wide(call[0], u"00000409", 9);
			else
				call.put_narrow(call[0], "00000409", 9);
			call.ret(1);
		});
		// The program whose keys the aliases of a console are for is always the command line.
		rare.registry.add(wide ? "GetConsoleInputExeNameW" : "GetConsoleInputExeNameA", 2, [wide](ApiCall &call) {
			constexpr std::u16string_view name = u"CMD.EXE";
			if (!call[1] || call.u32(0) <= name.size())
				return call.ret(name.size() + 1);
			if (wide)
				call.put_wide(call[1], name, name.size() + 1);
			else
				call.put_narrow(call[1], to_utf8(name), name.size() + 1);
			call.ret(name.size());
		});
	}
	rare.answer("SetConsoleInputExeNameA", 1, 1);
	rare.answer("SetConsoleInputExeNameW", 1, 1);
	rare.answer("GetNumberOfConsoleFonts", 0, 1);
	rare.answer("SetConsoleFont", 2, 1);
	rare.answer("SetConsoleIcon", 1, 1);
	rare.answer("SetConsoleKeyShortcuts", 4, 1);
	rare.answer("GetConsoleFontInfo", 4, 0);
	// A console here keeps no lines of its own: the terminal does.
	for (const auto *name : {"GetConsoleCommandHistoryA", "GetConsoleCommandHistoryW"})
		rare.answer(name, 3, 0);
	for (const auto *name : {"GetConsoleCommandHistoryLengthA", "GetConsoleCommandHistoryLengthW", "ExpungeConsoleCommandHistoryA", "ExpungeConsoleCommandHistoryW"})
		rare.answer(name, 1, 0);
}

/* ---- the machine and its processes ---- */

void register_machine(const Rare &rare)
{
	rare.registry.add("GetSystemRegistryQuota", 2, [](ApiCall &call) {
		constexpr uint32_t allowed = 0x08000000, used = 0x01000000;
		if (call[0])
			call.store<uint32_t>(call[0], allowed);
		if (call[1])
			call.store<uint32_t>(call[1], used);
		call.ret(1);
	});
	rare.registry.add("GetDevicePowerState", 2, [](ApiCall &call) {
		if (!call[1]) {
			call.fail(error_invalid_parameter);
			return;
		}
		call.store<uint32_t>(call[1], 1);
		call.ret(1);
	});
	// QueryIdleProcessorCycleTime(size, times), and with a group first: a time for each processor, of which none is told.
	for (const bool grouped : {false, true})
		rare.registry.add(grouped ? "QueryIdleProcessorCycleTimeEx" : "QueryIdleProcessorCycleTime", grouped ? 3 : 2, [rare, grouped](ApiCall &call) {
			const uint64_t size_at = call[grouped ? 1 : 0], times = call[grouped ? 2 : 1];
			const uint32_t needed = uint32_t(rare.ask(call, "GetActiveProcessorCount", {0xffff})) * 8;
			if (!size_at || (grouped && (call.u32(0) & 0xffff))) {
				call.fail(error_invalid_parameter);
				return;
			}
			const uint32_t room = call.load<uint32_t>(size_at);
			call.store<uint32_t>(size_at, needed);
			if (!times || room < needed) {
				if (times)
					call.fail(error_insufficient_buffer);
				else
					call.ret(1);
				return;
			}
			call.write(times, std::vector<uint8_t>(needed));
			call.ret(1);
		});
	// GetWriteWatch(flags, start, size, pages, count, size of a page): what the program wrote is not followed, so every page may have been.
	rare.registry.add("GetWriteWatch", 6, [](ApiCall &call) {
		constexpr uint64_t page = 4096;
		const size_t width = call.pointer_width();
		if (!call[3] || !call[4] || (call.u32(0) & ~1U) || !call[2]) {
			call.fail(error_invalid_parameter, UINT32_MAX);
			return;
		}
		const uint64_t first = call[1] / page, last = (call[1] + call[2] + page - 1) / page, room = call.load_pointer(call[4]);
		const uint64_t count = std::min(last - first, room);
		std::vector<uint8_t> pages(size_t(count) * width);
		for (uint64_t index = 0; index < count; ++index) {
			const uint64_t address = (first + index) * page;
			std::memcpy(pages.data() + index * width, &address, width);
		}
		call.write(call[3], pages);
		call.store_pointer(call[4], count);
		if (call[5])
			call.store<uint32_t>(call[5], uint32_t(page));
		call.ret(0);
	});
	rare.answer("ResetWriteWatch", 2, 0);
	rare.registry.add("QueryThreadpoolStackInformation", 2, [](ApiCall &call) {
		// TP_POOL_STACK_INFORMATION: what is reserved and what is there from the start.
		constexpr uint32_t reserved = 0x100000, committed = 0x1000;
		if (call[1]) {
			call.store_pointer(call[1], reserved);
			call.store_pointer(call[1] + call.pointer_width(), committed);
		}
		call.ret(call[1] != 0);
	});
	for (const auto &[name, words] : {std::pair{"SetThreadpoolStackInformation", 2U}, std::pair{"SetProcessAffinityUpdateMode", 2U}, std::pair{"SetProcessDefaultCpuSets", 3U},
			std::pair{"SetThreadSelectedCpuSets", 3U}, std::pair{"InitAtomTable", 1U}, std::pair{"SetTermsrvAppInstallMode", 1U},
			std::pair{"BaseFlushAppcompatCache", 0U}, std::pair{"RequestWakeupLatency", 1U}, std::pair{"RequestDeviceWakeup", 1U}})
		rare.answer(name, words, 1);
	for (const auto &[name, words] : {std::pair{"TermsrvAppInstallMode", 0U}, std::pair{"LoadAppInitDlls", 0U}, std::pair{"CmdBatNotification", 1U}, std::pair{"GlobalCompact", 1U},
			std::pair{"LocalCompact", 1U}, std::pair{"LocalShrink", 2U}, std::pair{"GetConsoleInputWaitHandle", 0U}})
		rare.answer(name, words, 0);
	rare.refuse("Heap32ListFirst", 2, error_no_more_files);
	rare.refuse("SetSystemTimeAdjustment", 2, error_privilege_not_held);
	rare.refuse("AllocateUserPhysicalPagesNuma", 4, error_privilege_not_held);
	rare.refuse("GetFirmwareEnvironmentVariableA", 4, error_privilege_not_held);
	rare.refuse("SetFirmwareEnvironmentVariableA", 4, error_privilege_not_held);
	rare.refuse("OpenProfileUserMapping", 0, error_call_not_implemented);
	rare.refuse("CloseProfileUserMapping", 0, error_call_not_implemented);
	for (const auto *name : {"K32GetWsChangesEx", "GetWsChangesEx"})
		rare.registry.add(name, 3, [](ApiCall &call) {
			const uint32_t record = uint32_t(call.pointer_width()) * 4;
			if (!call[1] || !call[2] || call.load<uint32_t>(call[2]) < record)
				call.fail(error_insufficient_buffer);
			else
				call.fail(error_no_more_items);
		});
}

}

void register_rare_kernel_api(ApiRegistry &registry)
{
	const Rare rare{registry};
	register_names(rare);
	register_serial(rare);
	register_texts(rare);
	register_sorting(rare);
	register_consoles(rare);
	register_machine(rare);
}

}
