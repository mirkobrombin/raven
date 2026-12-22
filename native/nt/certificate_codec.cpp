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

struct Schema {
	Op op;
	uint8_t tag = 0;
	std::vector<Schema> parts{};
	bool optional = false;
	// The parts in the order the structure has them, where it is another than the encoding's.
	std::vector<size_t> order{};
	Schema maybe(uint8_t other = 0) const
	{
		Schema copy = *this;
		copy.optional = true;
		copy.tag = other ? other : tag;
		return copy;
	}
};

const Schema any{Op::any}, identifier{Op::identifier, tag_identifier}, number{Op::number, tag_integer}, integer{Op::integer, tag_integer}, natural{Op::natural, tag_integer}, octets{Op::octets, tag_octets},
	bits{Op::bits, tag_bits}, boolean{Op::boolean, tag_boolean}, moment{Op::time}, alternative{Op::alternative};

Schema record(std::vector<Schema> fields) { return {Op::record, tag_sequence, std::move(fields)}; }
Schema list(Schema item, uint8_t tag = tag_sequence) { return {Op::list, tag, {std::move(item)}}; }
Schema wrapped(uint8_t tag, Schema inner) { return {Op::wrapped, tag, {std::move(inner)}, true}; }

const std::map<uint32_t, Schema> &schemas()
{
	static const std::map<uint32_t, Schema> known = [] {
		const auto algorithm = record({identifier, Schema{Op::parameters, 0, {}, true}}), key = record({algorithm, bits}), extensions = list(record({identifier, boolean.maybe(), octets}));
		const auto attribute = record({identifier, list(any, tag_set)}), names = list(alternative);
		const auto name = [](Op op) { return list(list(record({identifier, Schema{op}}), tag_set)); };
		return std::map<uint32_t, Schema>{
			{1, record({any, algorithm, Schema{Op::signature, tag_bits}})},
			{2, record({wrapped(context(0, true), number), integer, algorithm, any, record({moment, moment}), any, key, bits.maybe(context(1, false)), bits.maybe(context(2, false)),
				wrapped(context(3, true), extensions)})},
			{3, record({number.maybe(), algorithm, any, moment, moment.maybe(), list(record({integer, moment, extensions.maybe()})).maybe(), wrapped(context(0, true), extensions)})},
			{4, record({number, any, key, list(attribute, context(0, true))})},
			{5, extensions},
			{6, Schema{Op::value}},
			{7, name(Op::value)},
			{8, key},
			{9, record({octets.maybe(context(0, false)), wrapped(context(1, true), wrapped(context(4, true), any)), integer.maybe(context(2, false))})},
			{12, names},
			{13, record({bits, Schema{Op::flagged, tag_integer, {}, true}, list(any).maybe(context(0, true))})},
			{14, bits},
			{15, record({boolean.maybe(), Schema{Op::flagged, tag_integer, {}, true}})},
			{16, list(record({identifier, list(record({identifier, any.maybe()})).maybe()}))},
			{17, moment},
			{20, name(Op::wide_value)},
			{22, attribute},
			{24, Schema{Op::wide_value}},
			{25, octets},
			{26, bits},
			{27, number},
			{28, integer},
			{29, Schema{Op::number, tag_enumerated}},
			{30, moment},
			{31, record({octets.maybe(context(0, false)), names.maybe(context(1, true)), integer.maybe(context(2, false))})},
			{32, list(record({identifier, alternative}))},
			{33, record({identifier, wrapped(context(0, true), any)})},
			{34, list(any)},
			{35, list(record({Schema{Op::point_name, context(0, true), {names}, true}, bits.maybe(context(1, false)), names.maybe(context(2, true))}))},
			{36, list(identifier)},
			{38, natural},
			{39, record({natural, natural, natural})},
			{44, record({number, algorithm, octets, Schema{Op::pointer, context(0, true), {list(attribute, context(0, true))}, true}})},
			{45, record({algorithm, octets})},
			{47, record({natural, natural})},
			{48, list(attribute, tag_set)},
			{51, Schema{Op::trimmed, tag_bits}},
			{56, list(record({identifier, identifier}))},
			{64, record({identifier, number, Schema{Op::flagged, tag_integer, {}, true}})},
			{73, identifier},
			{74, algorithm},
			{rsa_private_numbers, record({number, natural, natural, natural, natural, natural, natural, natural, natural})},
			// The signer of a message, whose structure has the signature before the attributes.
			{500, Schema{Op::record, tag_sequence, {number, record({any, integer}), algorithm, list(attribute, context(0, true)).maybe(), algorithm, octets,
				list(attribute, context(1, true)).maybe()}, false, {0, 1, 2, 4, 5, 3, 6}}},
			{82, record({number, octets, wrapped(context(0, true), identifier), wrapped(context(1, true), bits)})},
		};
	}();
	return known;
}

struct Shape {
	size_t size, alignment;
	// Where the parts of a record are.
	std::vector<size_t> places{};
};
