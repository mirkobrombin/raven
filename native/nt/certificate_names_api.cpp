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

// Takes a text such as "CN=Name, O=\"Some, Inc.\" + OU=Unit" apart.
ParsedName parse_name(std::u16string_view text, uint32_t type)
{
	ParsedName out;
	const std::u16string_view separators = type & separate_by_comma ? u"," : type & separate_by_semicolon ? u";" : type & separate_by_line ? u"\r\n" : u",;";
	const auto blank = [](char16_t character) { return character == u' ' || character == u'\t' || character == u'\r' || character == u'\n'; };
	const auto separates = [&](char16_t character) { return separators.find(character) != separators.npos; };
	const auto fail = [&](uint32_t error, size_t at) {
		out.error = error;
		out.at = at;
		return out;
	};
	size_t at = 0;
	bool joined = false;
	while (true) {
		while (at < text.size() && (blank(text[at]) || (!joined && separates(text[at]))))
			++at;
		if (at == text.size())
			return joined ? fail(error_invalid_string, at) : out;
		const size_t start = at, equals = text.find(u'=', at);
		if (equals == text.npos)
			return fail(error_invalid_string, start);
		auto key = text.substr(start, equals - start);
		while (!key.empty() && blank(key.back()))
			key.remove_suffix(1);
		Attribute attribute{attribute_identifier(key), {}, {}, joined};
		if (attribute.oid.empty())
			return fail(error_invalid_string, start);
		for (at = equals + 1; at < text.size() && blank(text[at]) && !separates(text[at]);)
			++at;
		const size_t value = at;
		if (!(type & no_quotes) && at < text.size() && text[at] == u'"') {
			// A quote inside is written twice.
			for (++at;; ++at) {
				if (at == text.size())
					return fail(error_invalid_string, value);
				if (text[at] == u'"' && (at + 1 == text.size() || text[at + 1] != u'"'))
					break;
				at += text[at] == u'"';
				attribute.value += text[at];
			}
			for (++at; at < text.size() && blank(text[at]) && !separates(text[at]);)
				++at;
			if (at < text.size() && !separates(text[at]) && (type & no_plus || text[at] != u'+'))
				return fail(error_invalid_string, at);
		} else {
			while (at < text.size() && !separates(text[at]) && (type & no_plus || text[at] != u'+'))
				attribute.value += text[at++];
			while (!attribute.value.empty() && blank(attribute.value.back()))
				attribute.value.pop_back();
			if (attribute.value.starts_with(u'#')) {
				attribute.encoded = hexadecimal(std::u16string_view(attribute.value).substr(1));
				if (attribute.encoded.empty())
					return fail(error_not_numeric, value);
			}
		}
		const auto &plain = attribute.value;
		// Countries and serial numbers are printable text, addresses and domains ASCII.
		if (attribute.encoded.empty() && (attribute.oid == "2.5.4.6" || attribute.oid == "2.5.4.5") && !printable(plain))
			return fail(error_not_printable, value);
		if (attribute.encoded.empty() && (attribute.oid == "1.2.840.113549.1.9.1" || attribute.oid == "0.9.2342.19200300.100.1.25") &&
			std::any_of(plain.begin(), plain.end(), [](char16_t character) { return character > 0x7f; }))
			return fail(error_not_ascii, value);
		out.attributes.push_back(std::move(attribute));
		joined = at < text.size() && text[at] == u'+' && !(type & no_plus);
		at += joined;
	}
}
