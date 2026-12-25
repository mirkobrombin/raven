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
