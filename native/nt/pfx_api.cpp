#include "certificates.h"
#include "text.h"

#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/err.h>
#include <openssl/param_build.h>
#include <openssl/pkcs12.h>
#include <openssl/provider.h>

#include <cstring>

// The PFX functions of crypt32: files that carry certificates together with their private keys, under a password.

namespace raven {

namespace {

constexpr uint32_t error_not_enough_memory = 8, error_invalid_data = 13, error_invalid_password = 86, error_not_found = 0x80092004,
	error_bad_key_state = 0x8009000b, error_bad_encoding = 0x8009310b;
constexpr uint32_t property_key_provider = 2, property_friendly_name = 11;
constexpr uint32_t machine_key_set = 0x20;

using Key = std::shared_ptr<EVP_PKEY>;
using PfxFile = std::unique_ptr<PKCS12, decltype(&PKCS12_free)>;

// The host's build keeps the ciphers of older files, RC2 and 40-bit keys, in a provider of its own.
void allow_older_ciphers()
{
	static const bool loaded = [] {
		OSSL_PROVIDER_load(nullptr, "legacy");
		return OSSL_PROVIDER_load(nullptr, "default") != nullptr;
	}();
	(void)loaded;
}

PfxFile parse_pfx(const std::vector<uint8_t> &bytes)
{
	const unsigned char *at = bytes.data();
	return {d2i_PKCS12(nullptr, &at, long(bytes.size())), PKCS12_free};
}

// A password as OpenSSL takes it. A file tells no password from an empty one.
struct Password {
	std::optional<std::string> text;

	const char *data() const { return text ? text->c_str() : nullptr; }
	int size() const { return text ? int(text->size()) : 0; }
};

Password password_at(ApiCall &call, uint64_t address)
{
	return address ? Password{to_utf8(call.wide(address, 1024))} : Password{};
}

// The form of the password that opens the file.
std::optional<Password> opening_password(PKCS12 *file, const Password &password)
{
	allow_older_ciphers();
	if (PKCS12_verify_mac(file, password.data(), password.size()))
		return password;
	const Password other = password.text ? Password{} : Password{std::string()};
	if (!password.size() && PKCS12_verify_mac(file, other.data(), other.size()))
		return other;
	return std::nullopt;
}

// A certificate of a file with the name it is shown under.
struct PfxCertificate {
	X509Pointer certificate{nullptr, X509_free};
	std::u16string name;
};

struct PfxContents {
	std::vector<PfxCertificate> certificates;
	std::vector<Key> keys;
	bool complete = true;
};
