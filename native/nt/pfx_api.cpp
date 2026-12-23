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

void read_bags(const STACK_OF(PKCS12_SAFEBAG) *bags, const Password &password, PfxContents &contents)
{
	for (int index = 0; index < sk_PKCS12_SAFEBAG_num(bags); ++index) {
		const auto *bag = sk_PKCS12_SAFEBAG_value(bags, index);
		const int kind = PKCS12_SAFEBAG_get_nid(bag);
		if (kind == NID_safeContentsBag) {
			read_bags(PKCS12_SAFEBAG_get0_safes(bag), password, contents);
		} else if (kind == NID_certBag) {
			PfxCertificate item;
			item.certificate.reset(PKCS12_SAFEBAG_get1_cert(bag));
			if (!item.certificate)
				continue;
			if (char *name = PKCS12_get_friendlyname(const_cast<PKCS12_SAFEBAG *>(bag))) {
				item.name = from_utf8(name);
				OPENSSL_free(name);
			}
			contents.certificates.push_back(std::move(item));
		} else if (kind == NID_keyBag || kind == NID_pkcs8ShroudedKeyBag) {
			using KeyInfo = std::unique_ptr<PKCS8_PRIV_KEY_INFO, decltype(&PKCS8_PRIV_KEY_INFO_free)>;
			const KeyInfo opened(kind == NID_keyBag ? nullptr : PKCS12_decrypt_skey(bag, password.data(), password.size()), PKCS8_PRIV_KEY_INFO_free);
			const auto *info = kind == NID_keyBag ? PKCS12_SAFEBAG_get0_p8inf(bag) : opened.get();
			if (auto *key = info ? EVP_PKCS82PKEY(info) : nullptr)
				contents.keys.emplace_back(key, EVP_PKEY_free);
			else
				contents.complete = false;
		}
	}
}

PfxContents read_pfx(PKCS12 *file, const Password &password)
{
	PfxContents contents;
	STACK_OF(PKCS7) *safes = PKCS12_unpack_authsafes(file);
	contents.complete = safes != nullptr;
	for (int index = 0; safes && index < sk_PKCS7_num(safes); ++index) {
		auto *safe = sk_PKCS7_value(safes, index);
		STACK_OF(PKCS12_SAFEBAG) *bags = nullptr;
		if (PKCS7_type_is_data(safe))
			bags = PKCS12_unpack_p7data(safe);
		else if (PKCS7_type_is_encrypted(safe))
			bags = PKCS12_unpack_p7encdata(safe, password.data(), password.size());
		if (bags)
			read_bags(bags, password, contents);
		else
			contents.complete = false;
		sk_PKCS12_SAFEBAG_pop_free(bags, PKCS12_SAFEBAG_free);
	}
	sk_PKCS7_pop_free(safes, PKCS7_free);
	ERR_clear_error();
	return contents;
}

std::u16string container_name(const Encoding &certificate)
{
	unsigned char digest[EVP_MAX_MD_SIZE];
	unsigned int size = 0;
	EVP_Digest(certificate.data(), certificate.size(), digest, &size, EVP_sha1(), nullptr);
	std::u16string name = u"{";
	for (unsigned int index = 0; index < size; ++index)
		name += {u"0123456789abcdef"[digest[index] >> 4], u"0123456789abcdef"[digest[index] & 15]};
	return name + u"}";
}
