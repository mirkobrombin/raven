#include "certificate_codec.h"
#include "certificates.h"
#include "key_files.h"
#include "object_identifiers.h"
#include "text.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>

namespace raven {

namespace {

using Bytes = std::vector<uint8_t>;

constexpr uint32_t error_not_enough_memory = 8, error_file_not_found = 2, error_invalid_parameter = 87, error_more_data = 234, error_not_encoded = 0x80093100, error_bad_tag = 0x8009310b;
constexpr uint32_t capi_public = 19, capi_private = 43, cng_public = 72;
constexpr size_t key_header = 20;

bool holds_key(uint32_t type) { return type == capi_public || type == capi_private || type == cng_public; }

// A structure is named by a number or by the identifier of what holds it.
uint32_t structure_type(ApiCall &call, uint64_t type) { return type > 0xffff ? structure_of(call.narrow(type, 128)) : uint32_t(type); }

// The PUBLICKEYBLOB or PRIVATEKEYBLOB of the key at an address, whose sizes only its header tells.
Bytes key_at(ApiCall &call, uint32_t type, uint64_t address)
{
	const auto header = call.read(address, 24);
	const auto number = [&](size_t at) { return uint32_t(header[at] | header[at + 1] << 8 | header[at + 2] << 16 | uint32_t(header[at + 3]) << 24); };
	// The blob of CNG has the sizes of its exponent and its modulus after the bits.
	if (type == cng_public)
		return number(8) > 8 || number(12) > 2048 ? Bytes() : capi_blob(call.read(address, 24 + size_t(number(8)) + number(12)));
	const size_t length = number(12) / 8;
	return length > 2048 ? Bytes() : call.read(address, key_header + (type == capi_private ? length / 2 * 9 : length));
}

// The numbers of the key in the order PKCS #1 has them, each with its least significant byte first.
Bytes encode_key(const Bytes &blob, bool whole)
{
	if (blob.size() < key_header)
		return {};
	const size_t length = (blob[12] | size_t(blob[13]) << 8) / 8, half = length / 2;
	if (!length || blob.size() < key_header + (whole ? length / 2 * 9 : length))
		return {};
	const auto part = [&](size_t at, size_t size) { return Bytes(blob.begin() + ptrdiff_t(key_header + at), blob.begin() + ptrdiff_t(key_header + at + size)); };
	std::vector<Bytes> numbers{part(0, length), Bytes(blob.begin() + 16, blob.begin() + 20)};
	if (whole) {
		numbers.push_back(part(length + 5 * half, length));
		for (size_t index = 0; index < 5; ++index)
			numbers.push_back(part(length + index * half, half));
	}
	StructureImage image;
	const size_t first = image.reserve(8 + numbers.size() * 16) + (whole ? 8 : 0);
	for (size_t index = 0; index < numbers.size(); ++index) {
		const auto size = uint32_t(numbers[index].size());
		const size_t target = image.reserve(size);
		image.put(target, numbers[index].data(), size);
		image.put(first + index * 16, &size, 4);
		image.point(first + index * 16 + 8, target);
	}
	const HostStructure held(image);
	return encode_structure(whole ? rsa_private_numbers : rsa_public_numbers, 0, 8, false, [&](uint64_t at, size_t size) { return held.read(at, size); }).value_or(Bytes());
}

Bytes decode_key(uint32_t type, const Bytes &encoded)
{
	const bool whole = type == capi_private;
	const auto image = decode_structure(whole ? rsa_private_numbers : rsa_public_numbers, encoded, 8, false);
	if (!image)
		return {};
	const HostStructure held(*image);
	const size_t first = whole ? 8 : 0, length = held.number(first), half = length / 2, bits = length * 8;
	if (length > 2048 || (whole && length % 2) || held.number(first + 16) > 4)
		return {};
	Bytes blob{uint8_t(whole ? 7 : 6), 2, 0, 0, 0, 0xa4, 0, 0, 'R', 'S', 'A', uint8_t(whole ? '2' : '1'), uint8_t(bits), uint8_t(bits >> 8), 0, 0};
	const auto add = [&](size_t index, size_t size) {
		auto number = held.blob(first + index * 16);
		number.resize(size);
		blob.insert(blob.end(), number.begin(), number.end());
	};
	add(1, 4);
	add(0, length);
	if (whole) {
		for (const size_t index : {3, 4, 5, 6, 7})
			add(index, half);
		add(2, length);
	}
	return type == cng_public ? cng_blob(blob) : blob;
}

// Hands out what was made: in the caller's buffer after its size, or in memory of its own, which the caller's function gives if it names one.
void answer(ApiCall &call, KernelContext &context, bool allocate, uint64_t parameters, uint64_t out, uint64_t size_at, const std::function<Bytes(uint64_t)> &build, size_t size)
{
	const uint32_t capacity = size_at ? call.load<uint32_t>(size_at) : 0;
	if (size_at)
		call.store<uint32_t>(size_at, uint32_t(size));
	if (!out) {
		if (allocate)
			call.fail(error_invalid_parameter);
		else
			call.ret(1);
		return;
	}
	uint64_t block = out;
	if (allocate) {
		const size_t width = call.pointer_width();
		const uint64_t function = parameters && call.load<uint32_t>(parameters) >= 2 * width ? call.load_pointer(parameters + width) : 0;
		if (function) {
			const uint64_t wanted[] = {size};
			const auto result = context.call(function, wanted);
			if (result.stop != NativeStop::returned)
				throw result;
			block = result.value;
		} else {
			block = context.allocator.allocate(size, true);
		}
		if (!block) {
			call.fail(error_not_enough_memory);
			return;
		}
		call.store_pointer(out, block);
	} else if (capacity < size) {
		call.fail(error_more_data);
		return;
	}
	call.write(block, build(block));
	call.ret(1);
}

constexpr uint32_t trust_list = 37;

void encode(ApiCall &call, KernelContext &context, uint32_t flags, uint64_t parameters, uint64_t out, uint64_t size_at)
{
	constexpr uint32_t sorted_trust = 49;
	const auto asked = structure_type(call, call[1]), type = asked == sorted_trust ? trust_list : asked;
	if (!holds_key(type) && !has_structure(type)) {
		call.fail(error_file_not_found);
		return;
	}
	auto encoded = holds_key(type) ? encode_key(key_at(call, type, call[2]), type == capi_private)
										 : encode_structure(type, call[2], call.pointer_width(), flags & 8, [&call](uint64_t at, size_t size) { return call.read(at, size); }).value_or(Bytes());
	if (asked == sorted_trust && !encoded.empty()) {
		auto sorted = sorted_trust_list(encoded);
		if (!sorted) {
			call.fail(0x80070057);
			return;
		}
		encoded = std::move(*sorted);
	}
	if (encoded.empty()) {
		call.fail(error_not_encoded);
		return;
	}
	if (asked == trust_list)
		call.set_last_error(0);
	answer(call, context, flags & 0x8000, parameters, out, size_at, [&](uint64_t) { return encoded; }, encoded.size());
}

void decode(ApiCall &call, KernelContext &context, uint64_t parameters, uint64_t out, uint64_t size_at)
{
	constexpr uint32_t to_be_signed = 2, certificate = 1;
	const auto type = structure_type(call, call[1]);
	const uint32_t flags = call.u32(4);
	const size_t width = call.pointer_width();
	auto encoded = call.read(call[2], call.u32(3));
	if (holds_key(type)) {
		const auto blob = decode_key(type, encoded);
		if (blob.empty())
			call.fail(error_bad_tag);
		else
			answer(call, context, flags & 0x8000, parameters, out, size_at, [&](uint64_t) { return blob; }, blob.size());
		return;
	}
	if (!has_structure(type)) {
		call.fail(error_file_not_found);
		return;
	}
	// What is signed in a certificate, a list or a request is also found inside the signed whole.
	if (type >= 2 && type <= 4 && !(flags & to_be_signed))
		if (const auto whole = decode_structure(certificate, encoded, 8, false))
			encoded = HostStructure(*whole).blob(0);
	const auto image = decode_structure(type, encoded, width, flags & 8);
	if (!image) {
		call.fail(error_bad_tag);
		return;
	}
	if (type == trust_list)
		call.set_last_error(0);
	answer(call, context, flags & 0x8000, parameters, out, size_at, [&](uint64_t at) { return image->placed(at, width); }, image->bytes.size());
}

// The lines CryptFormatObject writes about an extension; none for one it does not know.
std::vector<std::u16string> describe(uint32_t type, const Bytes &encoded)
{
	const auto image = type && has_structure(type) ? decode_structure(type, encoded, 8, false) : std::nullopt;
	if (!image)
		return {};
	const HostStructure held(*image);
	std::vector<std::u16string> lines;
	const auto pairs = [](const Bytes &bytes, const char *between) {
		std::string text;
		char pair[4];
		for (const auto byte : bytes) {
			std::snprintf(pair, sizeof pair, "%02x", byte);
			text += (text.empty() ? "" : between) + std::string(pair);
		}
		return widen_ascii(text);
	};
	switch (type) {
	case 12: // the other names
		for (uint32_t index = 0; index < held.number(0); ++index) {
			const size_t entry = held.pointer(8) + index * 24;
			switch (held.number(entry)) {
			case 2: lines.push_back(u"RFC822 Name=" + held.wide(held.pointer(entry + 8))); break;
			case 3: lines.push_back(u"DNS Name=" + held.wide(held.pointer(entry + 8))); break;
			case 7: lines.push_back(u"URL=" + held.wide(held.pointer(entry + 8))); break;
			case 8: {
				const auto address = held.blob(entry + 8);
				std::string text;
				for (const auto byte : address)
					text += (text.empty() ? "" : ".") + std::to_string(byte);
				lines.push_back(u"IP Address=" + (address.size() == 4 ? widen_ascii(text) : pairs(address, " ")));
				break;
			}
			case 9: lines.push_back(u"Registered ID=" + widen_ascii(held.narrow(held.pointer(entry + 8)))); break;
			default: return {};
			}
		}
		break;
	case 14: { // the uses of the key
		static constexpr std::u16string_view uses[] = {u"Digital Signature", u"Non-Repudiation", u"Key Encipherment", u"Data Encipherment", u"Key Agreement", u"Certificate Signing",
			u"Off-line CRL Signing, CRL Signing", u"Encipher Only", u"Decipher Only"};
		const auto bits = held.blob(0);
		std::u16string text;
		for (size_t index = 0; index < std::size(uses); ++index)
			if (index / 8 < bits.size() && bits[index / 8] >> (7 - index % 8) & 1)
				text += (text.empty() ? u"" : u", ") + std::u16string(uses[index]);
		lines.push_back((text.empty() ? u"Unknown Key Usage" : text) + u" (" + pairs(bits, " ") + u")");
		break;
	}
	case 15: // the basic constraints
		lines.push_back(held.number(0) ? u"Subject Type=CA" : u"Subject Type=End Entity");
		lines.push_back(u"Path Length Constraint=" + (held.number(4) ? widen_ascii(std::to_string(held.number(8))) : u"None"));
		break;
	case 25: lines.push_back(pairs(held.blob(0), "")); break;
	case 36: // the purposes
		for (uint32_t index = 0; index < held.number(0); ++index) {
			const auto name = held.narrow(held.pointer(held.pointer(8) + index * 8));
			const auto *known = find_identifier(name, 7);
			lines.push_back((known ? std::u16string(known->name) : u"Unknown Key Usage") + u" (" + widen_ascii(name) + u")");
		}
		break;
	default: break;
	}
	return lines;
}

void format(ApiCall &call)
{
	constexpr uint32_t multi_line = 1, no_hexadecimal = 0x10;
	const bool lines = call.u32(2) & multi_line;
	const auto encoded = call.read(call[5], call.u32(6));
	std::u16string text;
	for (const auto &line : describe(structure_type(call, call[4]), encoded))
		text += lines ? line + u"\r\n" : (text.empty() ? u"" : u", ") + line;
	if (text.empty()) {
		if (call.u32(2) & no_hexadecimal) {
			call.fail(error_file_not_found);
			return;
		}
		for (const auto byte : encoded) {
			char pair[4];
			std::snprintf(pair, sizeof pair, "%02x", byte);
			text += (text.empty() ? u"" : u" ") + widen_ascii(pair);
		}
	}
	Bytes answered((text.size() + 1) * 2);
	std::memcpy(answered.data(), text.data(), text.size() * 2);
	answer_sized(call, call[7], call[8], answered);
}

// The hash of bytes for CryptHashCertificate, whose algorithm is a number, SHA-1 unless it is told, or the name of one of CNG.
void hash(ApiCall &call, const char *name, uint64_t data, uint32_t size)
{
	const EVP_MD *kind = name ? EVP_get_digestbyname(name) : nullptr;
	if (!kind) {
		call.fail(0x80090008);
		return;
	}
	const auto bytes = call.read(data, size);
	Bytes digest(size_t(EVP_MD_get_size(kind)));
	EVP_Digest(bytes.data(), bytes.size(), digest.data(), nullptr, kind, nullptr);
	answer_sized(call, call[5], call[6], digest);
}

}

void register_certificate_codec_api(ApiRegistry &registry, KernelContext &context)
{
	registry.add("CryptEncodeObject", 5, [&context](ApiCall &call) { encode(call, context, 0, 0, call[3], call[4]); });
	registry.add("CryptEncodeObjectEx", 7, [&context](ApiCall &call) { encode(call, context, call.u32(3), call[4], call[5], call[6]); });
	registry.add("CryptDecodeObject", 7, [&context](ApiCall &call) { decode(call, context, 0, call[5], call[6]); });
	registry.add("CryptDecodeObjectEx", 8, [&context](ApiCall &call) { decode(call, context, call[5], call[6], call[7]); });
	registry.add("CryptFormatObject", 9, format);
	registry.add("CryptHashCertificate", 7, [](ApiCall &call) {
		const uint32_t algorithm = call.u32(1) ? call.u32(1) : 0x8004;
		const auto known = object_identifiers();
		const auto found = std::find_if(known.begin(), known.end(), [&](const auto &entry) { return entry.group == 1 && entry.algorithm == algorithm; });
		hash(call, found == known.end() ? nullptr : to_utf8(found->cng).c_str(), call[3], call.u32(4));
	});
	registry.add("CryptHashCertificate2", 7, [](ApiCall &call) { hash(call, call[0] ? to_utf8(call.wide(call[0], 64)).c_str() : nullptr, call[3], call.u32(4)); });
	registry.add("CertOIDToAlgId", 1, [](ApiCall &call) {
		const auto *found = call[0] ? find_identifier(call.narrow(call[0], 128), 0) : nullptr;
		call.ret(found ? found->algorithm : 0);
	});
	// The text stays where it is once it was asked for.
	auto texts = std::make_shared<std::map<uint32_t, uint64_t>>();
	registry.add("CertAlgIdToOID", 1, [&context, texts](ApiCall &call) {
		const uint32_t algorithm = call.u32(0);
		const auto known = object_identifiers();
		const auto found = std::find_if(known.begin(), known.end(), [&](const auto &entry) { return algorithm && entry.group <= 4 && (entry.algorithm == algorithm || (entry.group == 3 && algorithm == 0x2400 && entry.algorithm == 0xa400)); });
		if (found == known.end()) {
			call.ret(0);
			return;
		}
		auto &text = (*texts)[algorithm];
		if (!text && (text = context.allocator.allocate(std::strlen(found->oid) + 1, true)))
			call.put_narrow(text, found->oid, std::strlen(found->oid) + 1);
		call.ret(text);
	});
	registry.add("CryptMemAlloc", 1, [&context](ApiCall &call) { call.ret(context.allocator.allocate(call.u32(0), true)); });
	registry.add("CryptMemRealloc", 2, [&context](ApiCall &call) {
		auto &allocator = context.allocator;
		const auto block = allocator.allocate(call.u32(1), true);
		const auto old = call[0] ? allocator.size(call[0]) : 0;
		if (block && old && old != UINT64_MAX)
			call.write(block, call.read(call[0], std::min<uint64_t>(old, call.u32(1))));
		if (block && call[0])
			allocator.release(call[0]);
		call.ret(block);
	});
	registry.add("CryptMemFree", 1, [&context](ApiCall &call) {
		if (call[0])
			context.allocator.release(call[0]);
		call.ret(0);
	});
}

}
