#include "certificate_codec.h"

#include "text.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>

namespace raven {

namespace {

using Bytes = std::vector<uint8_t>;

constexpr uint8_t tag_boolean = 1, tag_integer = 2, tag_bits = 3, tag_octets = 4, tag_null = 5, tag_identifier = 6, tag_enumerated = 10, tag_utf8 = 12, tag_utc = 23, tag_time = 24,
	tag_bmp = 30, tag_sequence = 0x30, tag_set = 0x31;

constexpr uint8_t context(uint8_t number, bool constructed) { return uint8_t((constructed ? 0xa0 : 0x80) | number); }

Bytes element(uint8_t tag, const Bytes &content)
{
	Bytes out{tag};
	if (content.size() < 0x80) {
		out.push_back(uint8_t(content.size()));
	} else {
		Bytes length;
		for (size_t value = content.size(); value; value >>= 8)
			length.insert(length.begin(), uint8_t(value));
		out.push_back(uint8_t(0x80 | length.size()));
		out.insert(out.end(), length.begin(), length.end());
	}
	out.insert(out.end(), content.begin(), content.end());
	return out;
}

// What is left of a piece of encoding.
class Cursor {
public:
	explicit Cursor(const Bytes &bytes) : at(bytes.data()), end(bytes.data() + bytes.size()) {}
	bool empty() const { return at == end; }
	uint8_t tag() const { return empty() ? 0 : *at; }
	struct Element {
		uint8_t tag;
		Bytes content, whole;
	};
	std::optional<Element> next()
	{
		const uint8_t *start = at;
		if (end - at < 2)
			return std::nullopt;
		const uint8_t tag = *at++;
		size_t length = *at++;
		if (length & 0x80) {
			size_t count = length & 0x7f;
			// The encodings here are definite, and no longer than four bytes can say.
			if (!count || count > 4 || size_t(end - at) < count)
				return std::nullopt;
			for (length = 0; count; --count)
				length = length << 8 | *at++;
		}
		if (size_t(end - at) < length || (tag & 0x1f) == 0x1f)
			return std::nullopt;
		at += length;
		return Element{tag, Bytes(at - length, at), Bytes(start, at)};
	}

private:
	const uint8_t *at, *end;
};

enum class Op {
	any,         // a blob with the encoding of anything
	parameters,  // the same after an algorithm, which says when it has none
	identifier,  // the text of an object identifier
	number,      // a DWORD
	flagged,     // a BOOL that says whether the DWORD after it counts
	integer,     // a blob, its least significant byte first
	natural,     // the same, never negative
	octets,      // a blob
	bits,        // a blob and its unused bits
	trimmed,     // the same without the zeros at its end
	signature,   // the same with the last byte first
	boolean,     // a BOOL
	time,        // a FILETIME
	record,      // the fields one after the other
	list,        // a count and an array
	wrapped,     // the same structure inside another tag
	pointer,     // the address of a structure
	alternative, // CERT_ALT_NAME_ENTRY
	point_name,  // CRL_DIST_POINT_NAME
	value,       // CERT_NAME_VALUE, text in the form its type has
	wide_value,  // the same with all text as UTF-16
};
