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

// The encoding of a name, whose parts are sets of attributes.
Bytes encode_name(const ParsedName &name, bool backwards)
{
	std::vector<std::vector<Bytes>> sets;
	for (const auto &attribute : name.attributes) {
		auto encoded = attribute.encoded;
		if (encoded.empty()) {
			const bool ascii = attribute.oid == "1.2.840.113549.1.9.1" || attribute.oid == "0.9.2342.19200300.100.1.25", simple = !ascii && printable(attribute.value);
			const auto text = to_utf8(attribute.value);
			encoded = der_value(ascii ? 22 : simple ? 19 : 12, Bytes(text.begin(), text.end()));
		}
		auto content = der_value(6, identifier_content(attribute.oid));
		content.insert(content.end(), encoded.begin(), encoded.end());
		if (!attribute.joined)
			sets.emplace_back();
		sets.back().push_back(der_value(0x30, content));
	}
	if (backwards)
		std::reverse(sets.begin(), sets.end());
	const auto joined = [](const std::vector<Bytes> &parts) {
		Bytes all;
		for (const auto &part : parts)
			all.insert(all.end(), part.begin(), part.end());
		return all;
	};
	std::vector<Bytes> encoded;
	for (auto &set : sets) {
		std::sort(set.begin(), set.end());
		encoded.push_back(der_value(0x31, joined(set)));
	}
	return der_value(0x30, joined(encoded));
}

void text_to_name(ApiCall &call, KernelContext &context, bool wide)
{
	const uint32_t code_page = context.launch.ansi_code_page;
	const auto text = wide ? call.wide(call[1], 32768) : from_ansi(call.narrow(call[1], 32768), code_page);
	const auto parsed = parse_name(text, call.u32(2));
	if (call[6])
		call.store_pointer(call[6], parsed.error ? call[1] + (wide ? parsed.at * 2 : to_ansi(text.substr(0, parsed.at), code_page).size()) : 0);
	if (!parsed.error) {
		answer_sized(call, call[4], call[5], encode_name(parsed, call.u32(2) & reversed));
		return;
	}
	call.store<uint32_t>(call[5], 0);
	call.fail(parsed.error);
}

// CertRDNValueToStr(type, value, text, size): the text of a value, whose length with its end is the answer.
void value_to_text(ApiCall &call, KernelContext &context, bool wide)
{
	const uint32_t type = call.u32(0) & 0xff, code_page = context.launch.ansi_code_page;
	const auto bytes = blob_bytes(call, call[1]);
	std::u16string text;
	if (type == bmp_value || type == utf8_value) {
		text.resize(bytes.size() / 2);
		std::memcpy(text.data(), bytes.data(), text.size() * 2);
	} else if (type > encoded_value) {
		text.assign(bytes.begin(), bytes.end());
	}
	const auto narrow = wide ? std::string() : to_ansi(text, code_page);
	const size_t length = wide ? text.size() : narrow.size();
	if (!call[2] || !call.u32(3)) {
		call.ret(length + 1);
		return;
	}
	const size_t kept = std::min<size_t>(length, call.u32(3) - 1);
	if (wide)
		call.put_wide(call[2], text.substr(0, kept), kept + 1);
	else
		call.put_narrow(call[2], narrow.substr(0, kept), kept + 1);
	call.ret(kept + 1);
}

}

void register_certificate_names_api(ApiRegistry &registry, KernelContext &context)
{
	for (const bool wide : {false, true}) {
		registry.add(wide ? "CertStrToNameW" : "CertStrToNameA", 7, [&context, wide](ApiCall &call) { text_to_name(call, context, wide); });
		registry.add(wide ? "CertRDNValueToStrW" : "CertRDNValueToStrA", 4, [&context, wide](ApiCall &call) { value_to_text(call, context, wide); });
	}
	// CertFindAttribute(identifier, count, attributes) and CertFindRDNAttr(identifier, name) walk what decoding gave.
	registry.add("CertFindAttribute", 3, [](ApiCall &call) {
		const size_t width = call.pointer_width();
		const auto wanted = call.narrow(call[0], 128);
		for (uint32_t index = 0; index < call.u32(1); ++index)
			if (const uint64_t entry = call[2] + index * 3 * width; call.narrow(call.load_pointer(entry), 128) == wanted) {
				call.ret(entry);
				return;
			}
		call.ret(0);
	});
	registry.add("CertFindRDNAttr", 2, [](ApiCall &call) {
		const size_t width = call.pointer_width();
		const auto wanted = call.narrow(call[0], 128);
		const uint64_t sets = call.load_pointer(call[1] + width);
		for (uint32_t set = 0; set < call.load<uint32_t>(call[1]); ++set) {
			const uint64_t members = sets + set * 2 * width, first = call.load_pointer(members + width);
			for (uint32_t index = 0; index < call.load<uint32_t>(members); ++index)
				if (const uint64_t entry = first + index * 4 * width; call.narrow(call.load_pointer(entry), 128) == wanted) {
					call.ret(entry);
					return;
				}
		}
		call.ret(0);
	});
}

}
