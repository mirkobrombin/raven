#include "certificates.h"
#include "text.h"

#include <openssl/pem.h>
#include <openssl/pkcs7.h>

#include <cstring>
#include <set>

// The written forms of crypt32's certificate stores: the serialized store, with the properties of its elements, and the PKCS #7 message
// that only carries certificates and revocation lists; in the program's memory and in files.

namespace raven {

namespace {

constexpr uint32_t error_file_not_found = 2, error_invalid_handle = 6, error_file_exists = 80, error_invalid_parameter = 87, error_invalid_argument = 0x80070057,
	error_not_found = 0x80092004, error_no_match = 0x80092009;
constexpr uint32_t as_store = 1, as_message = 2;
constexpr uint32_t certificate_element = 32, list_element = 33, trust_element = 34, store_magic = 0x54524543;
constexpr uint32_t property_key_provider = 2, property_store_name = 0x1000, property_access = 14;
// Handles, which mean nothing outside the process, and the use of the key, which its provider tells.
const std::set<uint32_t> transient_properties{1, 5, 6, 78, 79, 99, 100};

void put32(std::vector<uint8_t> &bytes, uint32_t value)
{
	for (int shift = 0; shift < 32; shift += 8)
		bytes.push_back(uint8_t(value >> shift));
}

uint32_t get32(std::span<const uint8_t> bytes, size_t at)
{
	uint32_t value = 0;
	std::memcpy(&value, bytes.data() + at, 4);
	return value;
}

void put_element(std::vector<uint8_t> &bytes, uint32_t kind, std::span<const uint8_t> value)
{
	for (const uint32_t word : {kind, 1U, uint32_t(value.size())})
		put32(bytes, word);
	bytes.insert(bytes.end(), value.begin(), value.end());
}

// The provider of a private key as stores keep it: seven numbers, with the places of the two names from the start, and the names.
std::vector<uint8_t> written_provider(const std::vector<uint8_t> &packed)
{
	const auto provider = KeyProvider::unpacked(packed);
	if (!provider)
		return {};
	std::vector<uint8_t> bytes;
	const uint32_t names = 28, second = names + uint32_t(provider->container.size() + 1) * 2;
	for (const uint32_t word : {names, second, provider->type, provider->flags, 0U, 0U, provider->use})
		put32(bytes, word);
	for (const auto *name : {&provider->container, &provider->provider})
		for (const char16_t character : *name + u'\0') {
			bytes.push_back(uint8_t(character));
			bytes.push_back(uint8_t(character >> 8));
		}
	return bytes;
}

std::vector<uint8_t> read_provider(std::span<const uint8_t> bytes)
{
	if (bytes.size() < 28)
		return {};
	const auto name = [&](size_t at) {
		std::u16string text;
		for (; at + 1 < bytes.size() && (bytes[at] || bytes[at + 1]); at += 2)
			text.push_back(char16_t(bytes[at] | bytes[at + 1] << 8));
		return text;
	};
	return KeyProvider{name(get32(bytes, 0)), name(get32(bytes, 4)), get32(bytes, 8), get32(bytes, 12), get32(bytes, 24)}.packed();
}

}

std::vector<uint8_t> written_element(uint32_t kind, const Encoding &encoded)
{
	std::vector<uint8_t> bytes;
	auto &properties = certificate_properties();
	const std::lock_guard guard(properties.lock);
	if (const auto known = properties.values.find(encoded); known != properties.values.end())
		for (const auto &[property, value] : known->second)
			if (!transient_properties.contains(property))
				put_element(bytes, property, property == property_key_provider ? written_provider(value) : value);
	put_element(bytes, kind, encoded);
	return bytes;
}
