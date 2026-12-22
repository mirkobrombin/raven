#include "certificates.h"
#include "text.h"

#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/pkcs12.h>
#include <openssl/provider.h>
#include <openssl/x509v3.h>

#include <chrono>
#include <cstring>
#include <optional>

// The certificate functions of crypt32 that work on what the stores hold: comparisons, uses, signatures, collections, PFX files and the
// private keys that come with them.

namespace raven {

namespace {

constexpr uint32_t error_invalid_handle = 6, error_not_enough_memory = 8, error_invalid_data = 13, error_invalid_password = 86, error_invalid_parameter = 87,
	error_more_data = 234, error_not_found = 0x80092004, error_no_key = 0x8009200b, error_bad_signature = 0x80090006, error_bad_encoding = 0x8009310b;
// The properties the runtime answers for itself: the provider of the private key, its handle and context, and the key's use.
constexpr uint32_t property_key_handle = 1, property_key_provider = 2, property_key_context = 5, property_key_use = 6, property_friendly_name = 11;

using Key = std::shared_ptr<EVP_PKEY>;

Key shared_key(EVP_PKEY *key) { return key ? Key(key, EVP_PKEY_free) : Key(); }

// Where CERT_INFO keeps what the comparisons read.
struct InfoLayout {
	size_t serial, issuer, not_before, not_after, subject, public_key, extension_count, extensions;

	explicit InfoLayout(size_t width)
	{
		Layout info(width);
		info.dword();
		serial = info.blob().first;
		info.pointer();
		info.blob();
		issuer = info.blob().first;
		not_before = info.reserve(8, 4);
		not_after = info.reserve(8, 4);
		subject = info.blob().first;
		public_key = info.pointer();
		info.blob();
		info.blob();
		info.dword();
		info.reserve(width == 4 ? 12 : 24, width);
		info.reserve(width == 4 ? 12 : 24, width);
		extension_count = info.dword();
		extensions = info.pointer();
	}
};

// CERT_EXTENSION: the identifier, whether it is critical, and the encoded value.
struct ExtensionLayout {
	size_t name, value, size;

	explicit ExtensionLayout(size_t width)
	{
		Layout extension(width);
		name = extension.pointer();
		extension.dword();
		value = extension.blob().first;
		size = extension.size();
	}
};

// The guest's address of the extension of a name in an array of them, or zero.
uint64_t find_extension(ApiCall &call, const std::string &name, uint32_t count, uint64_t extensions)
{
	const ExtensionLayout layout(call.pointer_width());
	for (uint32_t index = 0; extensions && index < count; ++index) {
		const auto at = extensions + index * layout.size;
		if (call.narrow(call.load_pointer(at + layout.name), 128) == name)
			return at;
	}
	return 0;
}

// Numbers of a CRYPT_INTEGER_BLOB, least significant byte first, are the same when they differ in leading zeros alone.
bool same_number(std::vector<uint8_t> first, std::vector<uint8_t> second)
{
	for (auto *number : {&first, &second})
		while (number->size() > 1 && !number->back())
			number->pop_back();
	return first == second;
}

uint64_t now_ticks()
{
	const auto now = std::chrono::system_clock::now().time_since_epoch();
	return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count() / 100) + 116444736000000000ULL;
}
