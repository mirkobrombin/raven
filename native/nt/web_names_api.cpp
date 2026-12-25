#include "kernel_context.h"
#include "text.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <ctime>
#include <optional>

// Addresses put together and dates read and written the way HTTP has them (winhttp.dll), and the names, domains and passwords the security
// calls keep in one (secur32.dll).

namespace raven {

namespace {

constexpr uint32_t error_not_supported = 50, error_invalid_parameter = 87, error_insufficient_buffer = 122, no_autodetection = 12180;

std::u16string number(uint32_t value, size_t width = 1)
{
	std::u16string text;
	for (; value || text.size() < width; value /= 10)
		text.insert(text.begin(), char16_t(u'0' + value % 10));
	return text;
}

// What an address may not hold as it is, as the bytes of UTF-8 past Latin.
std::u16string escaped(std::u16string_view text)
{
	constexpr std::u16string_view digits = u"0123456789ABCDEF", unsafe = u" \"#%<>[\\]^`{|}~";
	std::u16string out;
	for (size_t index = 0; index < text.size(); ++index) {
		const char16_t unit = text[index];
		if (unit > 0x20 && unit < 0x7f && unsafe.find(unit) == unsafe.npos) {
			out += unit;
			continue;
		}
		const bool pair = unit >= 0xd800 && unit < 0xdc00 && index + 1 < text.size();
		const auto bytes = unit < 0x100 ? std::string(1, char(unit)) : to_utf8(text.substr(index, pair ? 2 : 1));
		index += pair;
		for (const char byte : bytes)
			out += {u'%', digits[uint8_t(byte) >> 4], digits[uint8_t(byte) & 15]};
	}
	return out;
}

// URL_COMPONENTS: the scheme's text, length and number, then the host, its port, and the other parts, each a text with its length.
std::optional<std::u16string> address_of(ApiCall &call, uint64_t parts, bool escape)
{
	const uint64_t width = call.pointer_width(), step = 2 * width;
	const auto text = [&](uint64_t at) -> std::optional<std::u16string> {
		const auto address = call.load_pointer(at);
		if (!address)
			return std::nullopt;
		const uint32_t length = call.load<uint32_t>(at + width);
		return length ? call.counted(address, length) : std::u16string();
	};
	const uint64_t scheme_at = parts + width, host_at = parts + (width == 8 ? 24 : 16), user_at = host_at + width + 8;
	const uint32_t kind = call.load<uint32_t>(scheme_at + width + 4);
	const uint16_t port = call.load<uint16_t>(host_at + width + 4);
	const auto scheme = text(scheme_at).value_or(kind == 2 ? u"https" : u"http"), host = text(host_at).value_or(u"");
	const auto user = text(user_at), password = text(user_at + step), path = text(user_at + 2 * step), extra = text(user_at + 3 * step);
	if (password && !user)
		return std::nullopt;
	std::u16string address = scheme + u"://";
	if (user)
		address += *user + (password ? u':' + *password : u"") + u'@';
	address += host;
	if (port != (equal_fold(scheme, u"http") ? 80 : equal_fold(scheme, u"https") ? 443 : -1) && !host.empty())
		address += u':' + number(port);
	if (path)
		address += (path->starts_with(u'/') ? u"" : u"/") + (escape ? escaped(*path) : *path);
	// Windows leaves what comes after the path alone when there is no path. The mark in front of it is never escaped.
	if (extra && !extra->empty())
		address += escape && path ? extra->substr(0, 1) + escaped(std::u16string_view(*extra).substr(1)) : *extra;
	return address;
}

constexpr std::u16string_view days = u"SunMonTueWedThuFriSat", months = u"JanFebMarAprMayJunJulAugSepOctNovDec";

// Which of the three letter names a word starts with; none is -1.
int name_index(std::u16string_view names, std::u16string_view word)
{
	for (size_t index = 0; index < names.size(); index += 3)
		if (word.size() >= 3 && equal_fold(word.substr(0, 3), names.substr(index, 3)))
			return int(index / 3);
	return -1;
}

// SYSTEMTIME: the year, month, day of the week, day, hour, minute, second and thousandths.
using Time = std::array<uint16_t, 8>;

bool is_real(const Time &time)
{
	constexpr int lengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	const int year = time[0], month = time[1], day = time[3];
	if (year < 1601 || month < 1 || month > 12 || day < 1 || time[4] > 23 || time[5] > 59 || time[6] > 59)
		return false;
	const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
	return day <= lengths[month - 1] + (month == 2 && leap);
}

// The three forms servers send ("Sun, 06 Nov 1994 08:49:37 GMT", "Sunday, 06-Nov-94 08:49:37 GMT" and "Sun Nov  6 08:49:37 1994"): the day of
// the week comes first, the clock has colons, and of the other numbers the first is the day and the next the year.
std::optional<Time> read_date(std::u16string_view text)
{
	const auto digit = [](char16_t unit) { return unit >= u'0' && unit <= u'9'; };
	const auto letter = [](char16_t unit) { return (unit | 32) >= u'a' && (unit | 32) <= u'z'; };
	Time time{};
	int week_day = -1, month = -1, day = -1, year = -1;
	size_t at = 0, clock = 0;
	const auto value = [&] {
		uint32_t read = 0;
		for (; at < text.size() && digit(text[at]); ++at)
			read = std::min(read * 10 + (text[at] - u'0'), 65535u);
		return read;
	};
	while (at < text.size()) {
		if (letter(text[at])) {
			size_t end = at;
			while (end < text.size() && letter(text[end]))
				++end;
			const auto word = text.substr(at, end - at);
			if (week_day < 0 && (week_day = name_index(days, word)) < 0)
				return std::nullopt;
			else if (month < 0)
				month = name_index(months, word);
			at = end;
		} else if (digit(text[at])) {
			if (week_day < 0)
				return std::nullopt;
			const uint32_t read = value();
			if (at < text.size() && text[at] == u':') {
				for (time[4] = uint16_t(read); at < text.size() && text[at] == u':' && clock < 2; ++clock)
					++at, time[5 + clock] = uint16_t(value());
			} else if (day < 0) {
				day = int(read);
			} else if (year < 0) {
				year = int(read < 70 ? 2000 + read : read < 100 ? 1900 + read : read);
			}
		} else {
			++at;
		}
	}
	if (month < 0 || day < 0 || year < 0)
		return std::nullopt;
	time[0] = uint16_t(year), time[1] = uint16_t(month + 1), time[2] = uint16_t(week_day), time[3] = uint16_t(day);
	return is_real(time) ? std::optional(time) : std::nullopt;
}

void register_addresses(ApiRegistry &registry)
{
	// WinHttpCreateUrl(parts, flags, address, its length)
	registry.add("WinHttpCreateUrl", 4, [](ApiCall &call) {
		constexpr uint32_t escape = 0x80000000;
		const uint32_t size = call.pointer_width() == 8 ? 104 : 60;
		if (!call[0] || !call[3] || call.load<uint32_t>(call[0]) != size)
			return call.fail(error_invalid_parameter);
		const uint32_t room = call.load<uint32_t>(call[3]);
		const auto address = !call[2] && room ? std::nullopt : address_of(call, call[0], call.u32(1) & escape);
		if (!address)
			return call.fail(error_invalid_parameter);
		if (room <= address->size()) {
			call.store<uint32_t>(call[3], uint32_t(address->size() + 1));
			return call.fail(error_insufficient_buffer);
		}
		call.put_wide(call[2], *address, room);
		call.store<uint32_t>(call[3], uint32_t(address->size()));
		call.ret(1);
	});
	registry.add("WinHttpTimeFromSystemTime", 2, [](ApiCall &call) {
		if (!call[0] || !call[1])
			return call.fail(error_invalid_parameter);
		const auto time = call.load<Time>(call[0]);
		if (!is_real(time) || time[2] > 6)
			return call.fail(error_invalid_parameter);
		const auto text = std::u16string(days.substr(time[2] * 3, 3)) + u", " + number(time[3], 2) + u' ' + std::u16string(months.substr(time[1] * 3 - 3, 3)) + u' '
			+ number(time[0], 4) + u' ' + number(time[4], 2) + u':' + number(time[5], 2) + u':' + number(time[6], 2) + u" GMT";
		call.put_wide(call[1], text, text.size() + 1);
		call.ret(1);
	});
	registry.add("WinHttpTimeToSystemTime", 2, [](ApiCall &call) {
		if (!call[0] || !call[1])
			return call.fail(error_invalid_parameter);
		const auto text = call.wide(call[0], 1024);
		auto time = read_date(text);
		// A text without any number is no date, and stands for now.
		if (!time && text.find_first_of(u"0123456789") == text.npos) {
			const std::time_t now = std::time(nullptr);
			std::tm parts{};
			gmtime_r(&now, &parts);
			time = Time{uint16_t(parts.tm_year + 1900), uint16_t(parts.tm_mon + 1), uint16_t(parts.tm_wday), uint16_t(parts.tm_mday), uint16_t(parts.tm_hour),
				uint16_t(parts.tm_min), uint16_t(std::min(parts.tm_sec, 59)), 0};
		}
		if (!time)
			return call.fail(error_invalid_parameter);
		call.store(call[1], *time);
		call.ret(1);
	});
	registry.add("WinHttpCheckPlatform", 0, [](ApiCall &call) { call.ret(1); });
	// Nothing is kept from finding proxies, and the settings of connections are the ones of the user.
	registry.add("WinHttpResetAutoProxy", 2, [](ApiCall &call) { call.ret(0); });
	registry.add("WinHttpSetProxySettingsPerUser", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("WinHttpGetProxyForUrlEx2", 6, [](ApiCall &call) { call.ret(no_autodetection); });
	registry.add("WinHttpGetProxyResultEx", 2, [](ApiCall &call) { call.ret(no_autodetection); });
	registry.add("WinHttpFreeProxyResultEx", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("WinHttpGetProxySettingsVersion", 2, [](ApiCall &call) { call.ret(error_not_supported); });
	registry.add("WinHttpReadProxySettings", 7, [](ApiCall &call) { call.ret(error_not_supported); });
	registry.add("WinHttpWriteProxySettings", 3, [](ApiCall &call) { call.ret(error_not_supported); });
	registry.add("WinHttpFreeProxySettings", 1, [](ApiCall &call) { call.ret(0); });
}

// SEC_WINNT_AUTH_IDENTITY_W: the user, the domain and the password, each with its length, and which characters they have. The texts follow it
// in the same block.
struct Identity {
	std::array<std::optional<std::u16string>, 3> parts;
};

uint64_t part_at(ApiCall &call, uint64_t identity, size_t part)
{
	return identity + part * 2 * call.pointer_width();
}

Identity read_identity(ApiCall &call, uint64_t address)
{
	Identity identity;
	for (size_t part = 0; part < 3; ++part) {
		const auto at = part_at(call, address, part), text = call.load_pointer(at);
		const uint32_t length = call.load<uint32_t>(at + call.pointer_width());
		if (text)
			identity.parts[part] = length ? call.counted(text, length) : std::u16string();
	}
	return identity;
}

uint64_t make_identity(ApiCall &call, KernelContext &context, const Identity &identity)
{
	constexpr uint32_t wide_texts = 2;
	const uint64_t flags_at = part_at(call, 0, 3);
	uint64_t size = flags_at + 8;
	for (const auto &part : identity.parts)
		size += part ? 2 * (part->size() + 1) : 0;
	const auto address = context.allocator.allocate(size);
	if (!address)
		return 0;
	uint64_t text = address + flags_at + 8;
	for (size_t part = 0; part < 3; ++part) {
		if (!identity.parts[part])
			continue;
		const auto &value = *identity.parts[part];
		call.store_pointer(part_at(call, address, part), text);
		call.store<uint32_t>(part_at(call, address, part) + call.pointer_width(), uint32_t(value.size()));
		call.put_wide(text, value, value.size() + 1);
		text += 2 * (value.size() + 1);
	}
	call.store<uint32_t>(address + flags_at, wide_texts);
	return address;
}

void register_identities(ApiRegistry &registry, KernelContext &context)
{
	constexpr uint32_t no_memory = 0x80090300, invalid_token = 0x80090308;
	auto &allocator = context.allocator;
	const auto copy_text = [&allocator](ApiCall &call, const std::optional<std::u16string> &text) -> uint64_t {
		const auto address = text ? allocator.allocate(2 * (text->size() + 1)) : 0;
		if (address)
			call.put_wide(address, *text, text->size() + 1);
		return address;
	};
	// SspiEncodeStringsAsAuthIdentity(user, domain, password, identity)
	registry.add("SspiEncodeStringsAsAuthIdentity", 4, [&context](ApiCall &call) {
		Identity identity;
		for (size_t part = 0; part < 3; ++part)
			if (call[part])
				identity.parts[part] = call.wide(call[part], 4096);
		auto &[user, domain, password] = identity.parts;
		if (!call[3] || (!user && !domain && !password))
			return call.ret(invalid_token);
		if (const auto split = user && !domain ? user->find(u'\\') : std::u16string::npos; split != std::u16string::npos) {
			domain = user->substr(0, split);
			user->erase(0, split + 1);
		}
		const auto made = make_identity(call, context, identity);
		call.store_pointer(call[3], made);
		call.ret(made ? 0 : no_memory);
	});
	registry.add("SspiEncodeAuthIdentityAsStrings", 4, [copy_text](ApiCall &call) {
		if (!call[0] || !call[1] || !call[2])
			return call.ret(invalid_token);
		const auto identity = read_identity(call, call[0]);
		for (size_t part = 0; part < 3; ++part)
			if (call[part + 1])
				call.store_pointer(call[part + 1], copy_text(call, identity.parts[part]));
		call.ret(0);
	});
	registry.add("SspiCopyAuthIdentity", 2, [&context](ApiCall &call) {
		if (!call[0] || !call[1])
			return call.ret(invalid_token);
		const auto made = make_identity(call, context, read_identity(call, call[0]));
		call.store_pointer(call[1], made);
		call.ret(made ? 0 : no_memory);
	});
	for (const char *name : {"SspiFreeAuthIdentity", "SspiLocalFree"})
		registry.add(name, 1, [&allocator](ApiCall &call) {
			if (call[0])
				allocator.release(call[0]);
			call.ret(0);
		});
	registry.add("SspiZeroAuthIdentity", 1, [](ApiCall &call) {
		if (call[0]) {
			const auto at = part_at(call, call[0], 2), password = call.load_pointer(at);
			if (const uint32_t length = call.load<uint32_t>(at + call.pointer_width()); password && length)
				call.write(password, std::vector<uint8_t>(size_t(length) * 2));
		}
		call.ret(0);
	});
	// No other program can read the memory of this one, so a password stays there as it is.
	registry.add("SspiIsAuthIdentityEncrypted", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("SspiEncryptAuthIdentity", 1, [](ApiCall &call) { call.ret(call[0] ? 0 : invalid_token); });
	registry.add("SspiDecryptAuthIdentity", 1, [](ApiCall &call) { call.ret(call[0] ? 0 : invalid_token); });
	registry.add("SspiValidateAuthIdentity", 1, [](ApiCall &call) { call.ret(call[0] ? 0 : invalid_token); });
}

}

void register_web_names_api(ApiRegistry &registry, KernelContext &context)
{
	register_addresses(registry);
	register_identities(registry, context);
}

}
