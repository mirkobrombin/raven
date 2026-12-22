#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <openssl/evp.h>

// Private keys in the forms other programs and older interfaces keep them: PKCS #8, plain or sealed with a password, and the blobs of
// CryptoAPI, whose numbers start with their least significant byte.

namespace raven {

struct KeySeal {
	std::string password;
	std::vector<uint8_t> salt;
	int iterations = 2048;
};

// Empty when the key has no private half. A seal encrypts the key with triple DES under a key derived from the password, as PKCS #12 does.
std::vector<uint8_t> write_pkcs8(EVP_PKEY *key, const std::optional<KeySeal> &seal);

struct PrivateKeyFile {
	EVP_PKEY *key = nullptr;
	// The file says that the key is for signatures.
	bool signs = false;
	// It is sealed and the password does not open it.
	bool locked = false;
};
// The caller owns the key; there is none when the file makes no sense.
PrivateKeyFile read_pkcs8(const std::vector<uint8_t> &file, const std::optional<std::string> &password);

// Between the blobs of an RSA key in CNG, whole or public alone, and those of CryptoAPI; empty when the blob cannot be one.
std::vector<uint8_t> capi_blob(const std::vector<uint8_t> &cng);
std::vector<uint8_t> cng_blob(const std::vector<uint8_t> &capi);

}
