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
