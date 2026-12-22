#include "key_files.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <iterator>

#include <openssl/objects.h>
#include <openssl/pkcs12.h>
#include <openssl/x509.h>

namespace raven {

namespace {

constexpr uint32_t cng_public = 0x31415352, cng_full = 0x33415352, capi_private = 0x32415352;
constexpr uint32_t key_exchange = 0xa400;
constexpr size_t cng_header = 24, capi_header = 20;

template<typename Encode, typename Value> std::vector<uint8_t> encoded(Encode encode, Value *value)
{
	unsigned char *bytes = nullptr;
	const int length = value ? encode(value, &bytes) : 0;
	std::vector<uint8_t> out;
	if (length > 0)
		out.assign(bytes, bytes + length);
	OPENSSL_free(bytes);
	return out;
}

// The key usage a file gives among its attributes: the first bit is for signatures.
bool for_signatures(const PKCS8_PRIV_KEY_INFO *file)
{
	const auto *attributes = PKCS8_pkey_get0_attrs(file);
	const int index = attributes ? X509at_get_attr_by_NID(attributes, NID_key_usage, -1) : -1;
	const auto *value = index < 0 ? nullptr : X509_ATTRIBUTE_get0_type(X509at_get_attr(attributes, index), 0);
	return value && ASN1_TYPE_get(value) == V_ASN1_BIT_STRING && ASN1_BIT_STRING_get_bit(value->value.bit_string, 0);
}

}

std::vector<uint8_t> write_pkcs8(EVP_PKEY *key, const std::optional<KeySeal> &seal)
{
	PKCS8_PRIV_KEY_INFO *plain = key ? EVP_PKEY2PKCS8(key) : nullptr;
	std::vector<uint8_t> out;
	if (!plain)
		return out;
	if (seal) {
		auto salt = seal->salt;
		X509_SIG *sealed = PKCS8_encrypt(NID_pbe_WithSHA1And3_Key_TripleDES_CBC, nullptr, seal->password.c_str(), int(seal->password.size()), salt.empty() ? nullptr : salt.data(),
			int(salt.size()), seal->iterations, plain);
		out = encoded(i2d_X509_SIG, sealed);
		X509_SIG_free(sealed);
	} else {
		out = encoded(i2d_PKCS8_PRIV_KEY_INFO, plain);
	}
	PKCS8_PRIV_KEY_INFO_free(plain);
	return out;
}

PrivateKeyFile read_pkcs8(const std::vector<uint8_t> &file, const std::optional<std::string> &password)
{
	PrivateKeyFile read;
	const unsigned char *at = file.data();
	PKCS8_PRIV_KEY_INFO *plain = d2i_PKCS8_PRIV_KEY_INFO(nullptr, &at, long(file.size()));
	if (!plain) {
		at = file.data();
		X509_SIG *sealed = d2i_X509_SIG(nullptr, &at, long(file.size()));
		if (!sealed)
			return read;
		if (password)
			plain = PKCS8_decrypt(sealed, password->c_str(), int(password->size()));
		read.locked = !plain;
		X509_SIG_free(sealed);
	}
	if (plain) {
		read.key = EVP_PKCS82PKEY(plain);
		read.signs = for_signatures(plain);
		PKCS8_PRIV_KEY_INFO_free(plain);
	}
	return read;
}

std::vector<uint8_t> capi_blob(const std::vector<uint8_t> &cng)
{
	std::array<uint32_t, 6> header{};
	if (cng.size() < cng_header)
		return {};
	std::memcpy(header.data(), cng.data(), cng_header);
	const size_t exponent = header[2], length = header[3], half = length / 2;
	const bool full = header[0] == cng_full;
	// CryptoAPI has room for an exponent of four bytes and for primes of half the length.
	if ((!full && header[0] != cng_public) || exponent > 4 || length % 2 || (full && (header[4] != half || header[5] != half)) ||
		cng.size() < cng_header + exponent + length + (full ? 5 * half + length : 0))
		return {};
	uint32_t value = 0;
	for (size_t index = 0; index < exponent; ++index)
		value = value << 8 | cng[cng_header + index];
	std::vector<uint8_t> out{uint8_t(full ? 7 : 6), 2, 0, 0};
	for (const uint32_t word : {key_exchange, full ? capi_private : cng_public, header[1], value})
		for (int shift = 0; shift < 32; shift += 8)
			out.push_back(uint8_t(word >> shift));
	auto at = cng.begin() + ptrdiff_t(cng_header + exponent);
	const auto put = [&](size_t size) {
		out.insert(out.end(), std::make_reverse_iterator(at + ptrdiff_t(size)), std::make_reverse_iterator(at));
		at += ptrdiff_t(size);
	};
	put(length);
	for (int part = 0; full && part < 5; ++part)
		put(half);
	if (full)
		put(length);
	return out;
}

std::vector<uint8_t> cng_blob(const std::vector<uint8_t> &capi)
{
	std::array<uint32_t, 3> header{};
	if (capi.size() < capi_header)
		return {};
	std::memcpy(header.data(), capi.data() + 8, sizeof header);
	const bool full = capi[0] == 7 && header[0] == capi_private;
	const size_t length = header[1] / 8, half = length / 2;
	if ((!full && !(capi[0] == 6 && header[0] == cng_public)) || !length || header[1] % 16 || capi.size() < capi_header + length + (full ? 5 * half + length : 0))
		return {};
	std::vector<uint8_t> exponent;
	for (int shift = 24; shift >= 0; shift -= 8)
		if (const auto byte = uint8_t(header[2] >> shift); byte || !exponent.empty())
			exponent.push_back(byte);
	std::vector<uint8_t> out;
	for (const uint32_t word : {full ? cng_full : cng_public, header[1], uint32_t(exponent.size()), uint32_t(length), uint32_t(full ? half : 0), uint32_t(full ? half : 0)})
		for (int shift = 0; shift < 32; shift += 8)
			out.push_back(uint8_t(word >> shift));
	out.insert(out.end(), exponent.begin(), exponent.end());
	auto at = capi.begin() + ptrdiff_t(capi_header);
	const auto put = [&](size_t size) {
		out.insert(out.end(), std::make_reverse_iterator(at + ptrdiff_t(size)), std::make_reverse_iterator(at));
		at += ptrdiff_t(size);
	};
	put(length);
	for (int part = 0; full && part < 5; ++part)
		put(half);
	if (full)
		put(length);
	return out;
}

}
