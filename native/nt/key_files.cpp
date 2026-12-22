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
