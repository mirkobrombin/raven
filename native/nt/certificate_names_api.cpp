#include "certificate_codec.h"
#include "certificates.h"
#include "object_identifiers.h"
#include "text.h"

#include <algorithm>
#include <cstring>

namespace raven {

namespace {

using Bytes = std::vector<uint8_t>;

constexpr uint32_t error_invalid_string = 0x80092023, error_not_numeric = 0x80092024, error_not_printable = 0x80092025, error_not_ascii = 0x80092026;
constexpr uint32_t encoded_value = 1, bmp_value = 12, utf8_value = 13;
constexpr uint32_t separate_by_comma = 0x04000000, separate_by_semicolon = 0x40000000, separate_by_line = 0x08000000, no_plus = 0x20000000, no_quotes = 0x10000000, reversed = 0x02000000;

struct Attribute {
	std::string oid;
	std::u16string value;
	// The value was written as the hexadecimal digits of its encoding.
	Bytes encoded;
	// It belongs to the name before it.
	bool joined = false;
};

struct ParsedName {
	std::vector<Attribute> attributes;
	uint32_t error = 0;
	// Where the text stops making sense.
	size_t at = 0;
};

// The identifier of an attribute by the name texts give it, or by its number.
std::string attribute_identifier(std::u16string_view key)
{
	static constexpr std::pair<std::u16string_view, std::u16string_view> others[] = {
		{u"Email", u"E"}, {u"ST", u"S"}, {u"Title", u"T"}, {u"GivenName", u"G"}, {u"GN", u"G"}, {u"Initials", u"I"}};
	for (const auto &[other, name] : others)
		if (equal_fold(key, other))
			key = name;
	for (const auto &entry : object_identifiers())
		if (entry.group == 5 && equal_fold(entry.name, key))
			return entry.oid;
	auto number = to_utf8(key);
	if (number.size() > 4 && equal_fold(key.substr(0, 4), u"OID."))
		number.erase(0, 4);
	return identifier_content(number).empty() ? std::string() : number;
}

Bytes hexadecimal(std::u16string_view text)
{
	Bytes out;
	bool half = false;
	for (const auto character : text) {
		const int digit = character >= u'0' && character <= u'9' ? character - u'0' : (character | 32) >= u'a' && (character | 32) <= u'f' ? (character | 32) - u'a' + 10 : -1;
		if (character == u' ' && !half)
			continue;
		if (digit < 0)
			return {};
		if (half)
			out.back() = uint8_t(out.back() << 4 | digit);
		else
			out.push_back(uint8_t(digit));
		half = !half;
	}
	return half ? Bytes() : out;
}
