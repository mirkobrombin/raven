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
			{37, record({number.maybe(), list(identifier), octets.maybe(), integer.maybe(), moment, moment.maybe(), algorithm,
				list(record({octets, list(attribute, tag_set).maybe()})).maybe(), wrapped(context(0, true), extensions)})},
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

Shape shape(const Schema &schema, size_t width)
{
	switch (schema.op) {
	case Op::number:
	case Op::boolean: return {4, 4};
	case Op::flagged:
	case Op::time: return {8, 4};
	case Op::identifier:
	case Op::pointer: return {width, width};
	case Op::bits:
	case Op::trimmed:
	case Op::signature:
	case Op::alternative:
	case Op::point_name:
	case Op::value:
	case Op::wide_value: return {3 * width, width};
	case Op::wrapped: return shape(schema.parts[0], width);
	case Op::record: {
		Shape whole{0, 4, std::vector<size_t>(schema.parts.size())};
		for (size_t index = 0; index < schema.parts.size(); ++index) {
			const size_t part = schema.order.empty() ? index : schema.order[index];
			const auto held = shape(schema.parts[part], width);
			whole.places[part] = (whole.size + held.alignment - 1) / held.alignment * held.alignment;
			whole.size = whole.places[part] + held.size;
			whole.alignment = std::max(whole.alignment, held.alignment);
		}
		whole.size = (whole.size + whole.alignment - 1) / whole.alignment * whole.alignment;
		return whole;
	}
	default: return {2 * width, width};
	}
}

// The tags of text by the numbers CERT_RDN_* gives them.
constexpr uint8_t text_tags[] = {0, 0, tag_octets, 18, 19, 20, 21, 22, 25, 26, 27, 28, tag_bmp, tag_utf8};
constexpr uint32_t encoded_value = 1, printable_value = 4, bmp_value = 12, utf8_value = 13;

// 100-nanosecond steps since 1601 and the calendar.
constexpr int64_t second = 10000000, epoch_days = 134774;

std::string time_text(uint64_t ticks, bool &generalized)
{
	using namespace std::chrono;
	const int64_t seconds = int64_t(ticks / second), day = seconds / 86400, rest = seconds % 86400;
	const year_month_day date{sys_days{days{day - epoch_days}}};
	const int year = int(date.year());
	char text[40];
	generalized = year < 1950 || year >= 2050;
	if (generalized)
		std::snprintf(text, sizeof text, "%04d", year);
	else
		std::snprintf(text, sizeof text, "%02d", year % 100);
	std::snprintf(text + std::strlen(text), 30, "%02u%02u%02d%02d%02dZ", unsigned(date.month()), unsigned(date.day()), int(rest / 3600), int(rest / 60 % 60), int(rest % 60));
	return text;
}

std::optional<uint64_t> time_ticks(const Cursor::Element &found)
{
	using namespace std::chrono;
	size_t at = 0;
	const auto &text = found.content;
	const auto pair = [&]() -> int {
		if (at + 2 > text.size() || text[at] < '0' || text[at] > '9' || text[at + 1] < '0' || text[at + 1] > '9')
			return -1;
		at += 2;
		return (text[at - 2] - '0') * 10 + text[at - 1] - '0';
	};
	int year = pair();
	if (found.tag == tag_time)
		year = year * 100 + pair();
	else
		year += year < 50 ? 2000 : 1900;
	const int month = pair(), day = pair(), hour = pair(), minute = pair();
	int seconds = 0, offset = 0;
	if (at < text.size() && text[at] >= '0' && text[at] <= '9')
		seconds = pair();
	if (at < text.size() && text[at] == '.')
		while (++at < text.size() && text[at] >= '0' && text[at] <= '9')
			;
	if (at < text.size() && (text[at] == '+' || text[at] == '-')) {
		const int sign = text[at++] == '+' ? 1 : -1;
		const int hours = pair(), minutes = pair();
		if (hours < 0 || minutes < 0)
			return std::nullopt;
		offset = sign * (hours * 60 + minutes);
	}
	const year_month_day date{std::chrono::year{year}, std::chrono::month(unsigned(std::max(month, 0))), std::chrono::day(unsigned(std::max(day, 0)))};
	if (year < 1601 || !date.ok() || hour < 0 || hour > 23 || minute < 0 || minute > 59 || seconds < 0 || seconds > 60)
		return std::nullopt;
	const int64_t total = (int64_t(sys_days{date}.time_since_epoch().count()) + epoch_days) * 86400 + hour * 3600 + (minute - offset) * 60 + seconds;
	return total < 0 ? std::nullopt : std::optional(uint64_t(total) * second);
}

Bytes big_endian_text(const std::u16string &text)
{
	Bytes out;
	for (const auto character : text) {
		out.push_back(uint8_t(character >> 8));
		out.push_back(uint8_t(character));
	}
	return out;
}

class Encoder {
public:
	Encoder(size_t width, bool keep_signature, const ReadMemory &read) : width(width), keep_signature(keep_signature), read(read) {}

	// Nothing for a structure that cannot be encoded, no bytes for an optional part that is not there.
	std::optional<Bytes> encode(const Schema &schema, uint64_t at)
	{
		switch (schema.op) {
		case Op::any: return blob(at);
		case Op::parameters: {
			// The identifier stands before them. The signatures over elliptic curves leave them out, all others write a null.
			const auto value = blob(at);
			return !value.empty() || narrow(load(at - width, width)).starts_with("1.2.840.10045.4.") ? value : Bytes{tag_null, 0};
		}
		case Op::identifier: return named(schema.tag, load(at, width), schema.optional);
		case Op::number: return schema.optional && !load(at, 4) ? Bytes() : element(schema.tag, minimal(int32_t(load(at, 4))));
		case Op::flagged: return load(at, 4) ? element(schema.tag, minimal(int32_t(load(at + 4, 4)))) : Bytes();
		case Op::boolean: return schema.optional && !load(at, 4) ? Bytes() : element(schema.tag, {uint8_t(load(at, 4) ? 0xff : 0)});
		case Op::integer:
		case Op::natural: {
			auto value = blob(at);
			if (value.empty() && schema.optional)
				return value;
			std::reverse(value.begin(), value.end());
			return element(schema.tag, whole_number(std::move(value), schema.op == Op::natural));
		}
		case Op::octets: {
			const auto value = blob(at);
			return value.empty() && schema.optional ? value : element(schema.tag, value);
		}
		case Op::bits:
		case Op::trimmed:
		case Op::signature: return bit_string(schema, at);
		case Op::time: {
			const uint64_t ticks = load(at, 8);
			bool generalized = false;
			if (!ticks && schema.optional)
				return Bytes();
			const auto text = time_text(ticks, generalized);
			return element(generalized ? tag_time : tag_utc, Bytes(text.begin(), text.end()));
		}
		case Op::wrapped: {
			// What is not there is left out with its wrapping.
			const auto inner = encode(schema.parts[0].maybe(), at);
			return inner && !inner->empty() ? std::optional(element(schema.tag, *inner)) : inner;
		}
		case Op::pointer: return load(at, width) ? encode(schema.parts[0], load(at, width)) : Bytes();
		case Op::record: return fields(schema, at);
		case Op::list: return items(schema, at);
		case Op::alternative: return alternative_name(at);
		case Op::point_name: {
			if (load(at, 4) != 1)
				return load(at, 4) ? std::nullopt : std::optional(Bytes());
			auto name = schema.parts[0];
			name.tag = context(0, true);
			const auto inner = encode(name, at + width);
			return inner ? std::optional(element(schema.tag, *inner)) : std::nullopt;
		}
		case Op::value:
		case Op::wide_value: return text_value(at, schema.op == Op::wide_value);
		}
		return std::nullopt;
	}

private:
	uint64_t load(uint64_t at, size_t size)
	{
		uint64_t value = 0;
		const auto bytes = read(at, size);
		std::memcpy(&value, bytes.data(), std::min(size, bytes.size()));
		return value;
	}
	Bytes blob(uint64_t at)
	{
		const auto size = size_t(load(at, 4));
		const uint64_t data = load(at + width, width);
		return size && data ? read(data, size) : Bytes();
	}
	std::string narrow(uint64_t at)
	{
		std::string text;
		for (; text.size() < 256; ++at) {
			const auto character = char(load(at, 1));
			if (!character)
				break;
			text += character;
		}
		return text;
	}
	std::u16string wide(uint64_t at)
	{
		std::u16string text;
		for (; at && text.size() < 0x10000; at += 2) {
			const auto character = char16_t(load(at, 2));
			if (!character)
				break;
			text += character;
		}
		return text;
	}
	static Bytes minimal(int32_t value)
	{
		Bytes out;
		for (int shift = 24; shift >= 0; shift -= 8)
			out.push_back(uint8_t(uint32_t(value) >> shift));
		return whole_number(std::move(out), false);
	}
	// The shortest form of a number that starts with its most significant byte.
	static Bytes whole_number(Bytes value, bool is_natural)
	{
		if (value.empty() || (is_natural && value[0] & 0x80))
			value.insert(value.begin(), 0);
		size_t drop = 0;
		while (drop + 1 < value.size() && ((!value[drop] && !(value[drop + 1] & 0x80)) || (value[drop] == 0xff && value[drop + 1] & 0x80)))
			++drop;
		value.erase(value.begin(), value.begin() + ptrdiff_t(drop));
		return value;
	}
	std::optional<Bytes> named(uint8_t tag, uint64_t text, bool optional)
	{
		if (!text)
			return optional ? std::optional(Bytes()) : std::nullopt;
		const auto content = identifier_content(narrow(text));
		return content.empty() ? std::nullopt : std::optional(element(tag, content));
	}
	std::optional<Bytes> bit_string(const Schema &schema, uint64_t at)
	{
		auto value = blob(at);
		auto unused = uint8_t(load(at + 2 * width, 4) & 7);
		if (value.empty() && schema.optional)
			return value;
		if (schema.op == Op::signature && !keep_signature)
			std::reverse(value.begin(), value.end());
		if (schema.op == Op::trimmed) {
			if (!value.empty())
				value.back() &= uint8_t(0xff << unused);
			while (!value.empty() && !value.back())
				value.pop_back();
			for (unused = 0; !value.empty() && !(value.back() >> unused & 1);)
				++unused;
		}
		if (!value.empty())
			value.back() &= uint8_t(0xff << unused);
		value.insert(value.begin(), value.empty() ? 0 : unused);
		return element(schema.tag, value);
	}
	std::optional<Bytes> fields(const Schema &schema, uint64_t at)
	{
		Bytes content;
		const auto places = shape(schema, width).places;
		for (size_t part = 0; part < places.size(); ++part) {
			const auto encoded = encode(schema.parts[part], at + places[part]);
			if (!encoded)
				return std::nullopt;
			content.insert(content.end(), encoded->begin(), encoded->end());
		}
		return element(schema.tag, content);
	}
	std::optional<Bytes> items(const Schema &schema, uint64_t at)
	{
		const auto count = uint32_t(load(at, 4));
		const uint64_t first = load(at + width, width);
		if ((!count && schema.optional) || count > 0x10000)
			return count ? std::nullopt : std::optional(Bytes());
		std::vector<Bytes> encoded;
		const size_t size = shape(schema.parts[0], width).size;
		for (uint32_t index = 0; index < count; ++index) {
			auto item = encode(schema.parts[0], first + index * size);
			if (!item)
				return std::nullopt;
			encoded.push_back(std::move(*item));
		}
		// The members of a set stand in the order of their encodings.
		if (schema.tag == tag_set)
			std::sort(encoded.begin(), encoded.end());
		Bytes content;
		for (const auto &item : encoded)
			content.insert(content.end(), item.begin(), item.end());
		return element(schema.tag, content);
	}
	std::optional<Bytes> alternative_name(uint64_t at)
	{
		const auto choice = uint32_t(load(at, 4));
		const uint64_t held = at + width;
		if (choice < 1 || choice > 9)
			return std::nullopt;
		const auto tag = [choice](bool constructed) { return context(uint8_t(choice - 1), constructed); };
		switch (choice) {
		case 1: {
			const uint64_t other = load(held, width);
			const auto kind = named(tag_identifier, load(other, width), false);
			if (!kind)
				return std::nullopt;
			auto content = *kind;
			const auto value = element(context(0, true), blob(other + width));
			content.insert(content.end(), value.begin(), value.end());
			return element(tag(true), content);
		}
		case 4:
		case 5:
		case 6: return element(tag(true), blob(held));
		case 8: return element(tag(false), blob(held));
		case 9: return named(tag(false), load(held, width), false);
		default: {
			Bytes text;
			for (const auto character : wide(load(held, width))) {
				if (character > 0x7f)
					return std::nullopt;
				text.push_back(uint8_t(character));
			}
			return element(tag(false), text);
		}
		}
	}
	std::optional<Bytes> text_value(uint64_t at, bool all_wide)
	{
		auto type = uint32_t(load(at, 4) & 0xff);
		const auto data = blob(at + width);
		if (type == encoded_value)
			return data;
		const bool is_wide = all_wide ? type != 2 : type == bmp_value || type == utf8_value;
		if (type >= std::size(text_tags) || (!type && !all_wide))
			return std::nullopt;
		if (!is_wide)
			return element(text_tags[type], data);
		std::u16string text(data.size() / 2, u'\0');
		std::memcpy(text.data(), data.data(), text.size() * 2);
		if (data.empty())
			text = wide(load(at + 2 * width, width));
		if (!type)
			type = printable(text) ? printable_value : utf8_value;
		if (type == bmp_value)
			return element(tag_bmp, big_endian_text(text));
		if (type == utf8_value) {
			const auto encoded = to_utf8(text);
			return element(tag_utf8, Bytes(encoded.begin(), encoded.end()));
		}
		Bytes narrow_text;
		for (const auto character : text) {
			if (character > 0xff || (type == printable_value && !printable(std::u16string_view(&character, 1))))
				return std::nullopt;
			narrow_text.push_back(uint8_t(character));
		}
		return element(text_tags[type], narrow_text);
	}

	const size_t width;
	const bool keep_signature;
	const ReadMemory &read;
};

class Decoder {
public:
	Decoder(StructureImage &image, size_t width, bool keep_signature) : image(image), width(width), keep_signature(keep_signature) {}

	bool decode(const Schema &schema, Cursor &from, size_t at)
	{
		if (schema.op == Op::record)
			return fields(schema, from, at);
		if (schema.op == Op::pointer) {
			if (from.tag() != schema.tag)
				return true;
			const size_t target = image.reserve(shape(schema.parts[0], width).size);
			image.point(at, target);
			return decode(schema.parts[0], from, target);
		}
		const bool is_time = schema.op == Op::time;
		if (schema.optional && (from.empty() || (is_time ? from.tag() != tag_utc && from.tag() != tag_time : schema.tag && from.tag() != schema.tag)))
			return true;
		const auto found = from.next();
		if (!found || (schema.tag && found->tag != schema.tag))
			return false;
		const auto &content = found->content;
		switch (schema.op) {
		case Op::any:
		case Op::parameters: return blob(at, found->whole);
		case Op::identifier: return narrow(at, identifier_text(content));
		case Op::number: return put_number(at, content);
		case Op::flagged: return put(at, 1) && put_number(at + 4, content);
		case Op::boolean: return content.size() == 1 && put(at, content[0] != 0);
		case Op::integer:
		case Op::natural: {
			auto value = content;
			if (value.empty())
				return false;
			if (schema.op == Op::natural && value.size() > 1 && !value[0])
				value.erase(value.begin());
			std::reverse(value.begin(), value.end());
			return blob(at, value);
		}
		case Op::octets: return blob(at, content);
		case Op::bits:
		case Op::trimmed:
		case Op::signature: {
			if (content.empty() || content[0] > 7)
				return false;
			Bytes value(content.begin() + 1, content.end());
			if (schema.op == Op::signature && !keep_signature)
				std::reverse(value.begin(), value.end());
			return blob(at, value) && put(at + 2 * width, content[0]);
		}
		case Op::time: {
			const auto ticks = found->tag == tag_utc || found->tag == tag_time ? time_ticks(*found) : std::nullopt;
			if (ticks)
				image.put(at, &*ticks, 8);
			return ticks.has_value();
		}
		case Op::wrapped: {
			Cursor inside(content);
			return decode(schema.parts[0], inside, at);
		}
		case Op::list: return items(schema.parts[0], content, at);
		case Op::alternative: return alternative_name(*found, at);
		case Op::point_name: {
			Cursor inside(content);
			const auto name = inside.next();
			// The other form, a name relative to the issuer's, has no fields.
			if (!name)
				return false;
			return name->tag == context(0, true) ? put(at, 1) && items(alternative, name->content, at + width) : put(at, 2);
		}
		case Op::value:
		case Op::wide_value: return text_value(*found, schema.op == Op::wide_value, at);
		default: return false;
		}
	}

private:
	bool put(size_t at, uint32_t value)
	{
		image.put(at, &value, 4);
		return true;
	}
	bool put_number(size_t at, const Bytes &content)
	{
		if (content.empty() || content.size() > 5 || (content.size() == 5 && content[0]))
			return false;
		uint32_t value = content[0] & 0x80 ? ~0U : 0;
		for (const auto byte : content)
			value = value << 8 | byte;
		return put(at, value);
	}
	bool blob(size_t at, const Bytes &value)
	{
		put(at, uint32_t(value.size()));
		return pointed(at + width, value);
	}
	bool pointed(size_t at, const Bytes &value)
	{
		if (!value.empty()) {
			const size_t target = image.reserve(value.size());
			image.put(target, value.data(), value.size());
			image.point(at, target);
		}
		return true;
	}
	bool narrow(size_t at, const std::string &text)
	{
		Bytes value(text.begin(), text.end());
		value.push_back(0);
		return !text.empty() && pointed(at, value);
	}
	bool wide(size_t at, const std::u16string &text)
	{
		Bytes value((text.size() + 1) * 2);
		std::memcpy(value.data(), text.data(), text.size() * 2);
		return pointed(at, value);
	}
	bool fields(const Schema &schema, Cursor &from, size_t at)
	{
		if (schema.optional && from.tag() != schema.tag)
			return true;
		const auto found = from.next();
		if (!found || found->tag != schema.tag)
			return false;
		Cursor inside(found->content);
		const auto places = shape(schema, width).places;
		for (size_t part = 0; part < places.size(); ++part)
			if (!decode(schema.parts[part], inside, at + places[part]))
				return false;
		return true;
	}
	bool items(const Schema &item, const Bytes &content, size_t at)
	{
		uint32_t count = 0;
		for (Cursor counted(content); !counted.empty(); ++count)
			if (!counted.next())
				return false;
		put(at, count);
		if (!count)
			return true;
		const size_t size = shape(item, width).size, first = image.reserve(count * size);
		image.point(at + width, first);
		Cursor inside(content);
		for (uint32_t index = 0; index < count; ++index)
			if (!decode(item, inside, first + index * size))
				return false;
		return true;
	}
	bool alternative_name(const Cursor::Element &found, size_t at)
	{
		const uint32_t choice = (found.tag & 0x1f) + 1;
		const size_t held = at + width;
		if ((found.tag & 0xc0) != 0x80 || choice > 9)
			return false;
		put(at, choice);
		switch (choice) {
		case 1: {
			Cursor inside(found.content);
			const auto kind = inside.next(), value = inside.next();
			const size_t other = image.reserve(3 * width);
			image.point(held, other);
			return kind && value && kind->tag == tag_identifier && narrow(other, identifier_text(kind->content)) && blob(other + width, value->content);
		}
		case 4:
		case 5:
		case 6:
		case 8: return blob(held, found.content);
		case 9: return narrow(held, identifier_text(found.content));
		default: return wide(held, std::u16string(found.content.begin(), found.content.end()));
		}
	}
	bool text_value(const Cursor::Element &found, bool all_wide, size_t at)
	{
		const auto known = std::find(std::begin(text_tags) + 2, std::end(text_tags), found.tag);
		if (known == std::end(text_tags))
			return put(at, encoded_value) && blob(at + width, found.whole);
		const auto type = uint32_t(known - std::begin(text_tags));
		put(at, type);
		const auto &content = found.content;
		std::u16string text;
		if (type == utf8_value) {
			text = from_utf8(std::string(content.begin(), content.end()));
		} else if (type == bmp_value) {
			for (size_t index = 0; index + 1 < content.size(); index += 2)
				text += char16_t(content[index] << 8 | content[index + 1]);
		} else if (all_wide && type != 2) {
			text.assign(content.begin(), content.end());
		} else {
			// The text of a narrow value ends with a zero its size does not count.
			auto value = content;
			value.push_back(0);
			return put(at + width, uint32_t(content.size())) && pointed(at + 2 * width, value);
		}
		return put(at + width, uint32_t(text.size() * 2)) && wide(at + 2 * width, text);
	}

	StructureImage &image;
	const size_t width;
	const bool keep_signature;
};

}

size_t StructureImage::reserve(size_t size)
{
	const size_t at = (bytes.size() + 7) / 8 * 8;
	bytes.resize(at + size);
	return at;
}

void StructureImage::put(size_t at, const void *value, size_t size)
{
	if (size)
		std::memcpy(bytes.data() + at, value, size);
}

std::vector<uint8_t> StructureImage::placed(uint64_t address, size_t width) const
{
	auto out = bytes;
	for (const auto &[at, target] : links) {
		const uint64_t pointer = address + target;
		std::memcpy(out.data() + at, &pointer, width);
	}
	return out;
}

uint32_t structure_of(std::string_view name)
{
	static const std::map<std::string_view, uint32_t> known{
		{"1.2.840.113549.1.1.1", 19}, {"1.2.840.113549.1.9.4", 25}, {"1.2.840.113549.1.9.5", 17}, {"1.2.840.113549.1.9.6", 500}, {"1.2.840.113549.1.9.14", 5},
		{"1.3.6.1.4.1.311.2.1.14", 5}, {"1.3.6.1.4.1.311.10.1", 37}, {"1.3.6.1.4.1.311.20.2", 24}, {"1.3.6.1.4.1.311.21.1", 27}, {"1.3.6.1.4.1.311.21.7", 64}, {"1.3.6.1.4.1.311.21.10", 16},
		{"1.3.6.1.5.5.7.1.1", 32}, {"1.3.6.1.5.5.7.1.11", 32}, {"2.5.29.1", 9}, {"2.5.29.7", 12}, {"2.5.29.8", 12}, {"2.5.29.10", 13}, {"2.5.29.14", 25}, {"2.5.29.15", 14},
		{"2.5.29.17", 12}, {"2.5.29.18", 12}, {"2.5.29.19", 15}, {"2.5.29.20", 27}, {"2.5.29.21", 29}, {"2.5.29.27", 27}, {"2.5.29.31", 35}, {"2.5.29.32", 16}, {"2.5.29.33", 56},
		{"2.5.29.35", 31}, {"2.5.29.37", 36}, {"2.5.29.46", 35},
	};
	const auto found = known.find(name);
	return found == known.end() ? 0 : found->second;
}

bool has_structure(uint32_t type) { return schemas().contains(type); }

std::optional<std::vector<uint8_t>> encode_structure(uint32_t type, uint64_t address, size_t width, bool keep_signature, const ReadMemory &read)
{
	const auto found = schemas().find(type);
	return found == schemas().end() ? std::nullopt : Encoder(width, keep_signature, read).encode(found->second, address);
}

std::optional<StructureImage> decode_structure(uint32_t type, const std::vector<uint8_t> &encoded, size_t width, bool keep_signature)
{
	const auto found = schemas().find(type);
	if (found == schemas().end())
		return std::nullopt;
	StructureImage image;
	const size_t at = image.reserve(shape(found->second, width).size);
	Cursor from(encoded);
	return Decoder(image, width, keep_signature).decode(found->second, from, at) ? std::optional(std::move(image)) : std::nullopt;
}

uint64_t HostStructure::load(size_t at, size_t size) const
{
	uint64_t value = 0;
	if (at + size <= bytes.size())
		std::memcpy(&value, bytes.data() + at, size);
	return value;
}

std::vector<uint8_t> HostStructure::read(uint64_t at, size_t size) const
{
	return at <= bytes.size() && size <= bytes.size() - at ? Bytes(bytes.begin() + ptrdiff_t(at), bytes.begin() + ptrdiff_t(at + size)) : Bytes();
}

std::string HostStructure::narrow(size_t at) const
{
	std::string text;
	while (const auto character = char(load(at++, 1)))
		text += character;
	return text;
}

std::u16string HostStructure::wide(size_t at) const
{
	std::u16string text;
	while (const auto character = char16_t(load(at, 2))) {
		text += character;
		at += 2;
	}
	return text;
}

std::vector<uint8_t> identifier_content(std::string_view text)
{
	std::vector<uint64_t> arcs;
	bool digit = false;
	for (const auto character : text) {
		if (character == '.' && digit) {
			digit = false;
		} else if (character >= '0' && character <= '9') {
			if (!digit)
				arcs.push_back(0);
			digit = true;
			arcs.back() = arcs.back() * 10 + uint64_t(character - '0');
			if (arcs.back() > 0xffffffff)
				return {};
		} else {
			return {};
		}
	}
	if (!digit || arcs.size() < 2 || arcs[0] > 2 || (arcs[0] < 2 && arcs[1] > 39))
		return {};
	arcs[1] += arcs[0] * 40;
	Bytes out;
	for (size_t index = 1; index < arcs.size(); ++index) {
		int shift = 0;
		while (arcs[index] >> (shift + 7))
			shift += 7;
		for (; shift >= 0; shift -= 7)
			out.push_back(uint8_t((arcs[index] >> shift & 0x7f) | (shift ? 0x80 : 0)));
	}
	return out;
}

std::string identifier_text(const std::vector<uint8_t> &content)
{
	std::string text;
	uint64_t arc = 0;
	if (content.empty() || content.back() & 0x80)
		return text;
	for (const auto byte : content) {
		if (arc >> 56)
			return {};
		arc = arc << 7 | (byte & 0x7f);
		if (byte & 0x80)
			continue;
		if (text.empty()) {
			const uint64_t first = std::min<uint64_t>(arc / 40, 2);
			text = std::to_string(first);
			arc -= first * 40;
		}
		text += "." + std::to_string(arc);
		arc = 0;
	}
	return text;
}

bool printable(std::u16string_view text)
{
	return std::all_of(text.begin(), text.end(), [](char16_t character) {
		return (character >= u'a' && character <= u'z') || (character >= u'A' && character <= u'Z') || (character >= u'0' && character <= u'9') ||
			std::u16string_view(u" '()+,-./:=?").find(character) != std::u16string_view::npos;
	});
}

}
