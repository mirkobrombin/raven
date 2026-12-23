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

std::vector<std::string> use_names(const EXTENDED_KEY_USAGE *uses)
{
	std::vector<std::string> names;
	for (int index = 0; index < sk_ASN1_OBJECT_num(uses); ++index) {
		char text[80] = {};
		OBJ_obj2txt(text, sizeof text, sk_ASN1_OBJECT_value(uses, index), 1);
		names.push_back(text);
	}
	return names;
}

// The uses a certificate's extended key usage names, as dotted identifiers; nothing when it names none.
std::optional<std::vector<std::string>> key_uses(X509 *certificate)
{
	const std::unique_ptr<EXTENDED_KEY_USAGE, decltype(&EXTENDED_KEY_USAGE_free)> uses(certificate ?
		static_cast<EXTENDED_KEY_USAGE *>(X509_get_ext_d2i(certificate, NID_ext_key_usage, nullptr, nullptr)) : nullptr, EXTENDED_KEY_USAGE_free);
	return uses ? std::optional(use_names(uses.get())) : std::nullopt;
}

std::vector<uint8_t> number_bytes(EVP_PKEY *key, const char *name, size_t size)
{
	std::vector<uint8_t> bytes(size);
	BIGNUM *number = nullptr;
	const bool found = EVP_PKEY_get_bn_param(key, name, &number) == 1 && BN_bn2lebinpad(number, bytes.data(), int(size)) == int(size);
	BN_clear_free(number);
	return found ? bytes : std::vector<uint8_t>();
}

// Older PFX files seal their certificates with RC2, which OpenSSL keeps in a provider of its own.
void allow_older_ciphers()
{
	static const bool loaded = [] {
		OSSL_PROVIDER_load(nullptr, "legacy");
		return OSSL_PROVIDER_load(nullptr, "default") != nullptr;
	}();
	(void)loaded;
}

using Pfx = std::unique_ptr<PKCS12, decltype(&PKCS12_free)>;

Pfx parse_pfx(std::span<const uint8_t> bytes)
{
	const unsigned char *at = bytes.data();
	return Pfx(d2i_PKCS12(nullptr, &at, long(bytes.size())), PKCS12_free);
}

// The password a PFX file opens with: files without one were written with none or with an empty text, which differ.
std::optional<std::string> pfx_password(PKCS12 *file, const std::string &password)
{
	allow_older_ciphers();
	if (PKCS12_verify_mac(file, password.c_str(), int(password.size())) || (password.empty() && PKCS12_verify_mac(file, nullptr, 0)))
		return password;
	return std::nullopt;
}

// The public key an issuer signs with: of a CERT_PUBLIC_KEY_INFO (1), a certificate (2) or the first certificate of a chain (3).
Key issuer_key(ApiCall &call, uint32_t type, uint64_t issuer)
{
	if (type == 1) {
		const auto encoded = encoded_public_key(call, issuer);
		const unsigned char *at = encoded.data();
		return shared_key(d2i_PUBKEY(nullptr, &at, long(encoded.size())));
	}
	if (type == 3) {
		const size_t width = call.pointer_width();
		// CERT_CHAIN_CONTEXT and CERT_SIMPLE_CHAIN both keep their array behind four numbers, and the element its certificate behind one.
		const auto simple = call.load_pointer(call.load_pointer(issuer + 16));
		issuer = call.load_pointer(call.load_pointer(call.load_pointer(simple + 16)) + width);
	}
	const auto certificate = parse_certificate(certificate_encoding(call, issuer));
	return certificate ? shared_key(X509_get_pubkey(certificate.get())) : Key();
}

// Whether a certificate, a revocation list or a request carries the signature of a key; nothing when the bytes are none of them.
std::optional<bool> signed_by(std::span<const uint8_t> encoded, EVP_PKEY *key)
{
	if (const auto certificate = parse_certificate(encoded))
		return X509_verify(certificate.get(), key) == 1;
	const unsigned char *at = encoded.data();
	if (std::unique_ptr<X509_CRL, decltype(&X509_CRL_free)> list(d2i_X509_CRL(nullptr, &at, long(encoded.size())), X509_CRL_free); list)
		return X509_CRL_verify(list.get(), key) == 1;
	at = encoded.data();
	if (std::unique_ptr<X509_REQ, decltype(&X509_REQ_free)> request(d2i_X509_REQ(nullptr, &at, long(encoded.size())), X509_REQ_free); request)
		return X509_REQ_verify(request.get(), key) == 1;
	return std::nullopt;
}

}

std::vector<uint8_t> CertificateProperties::value(const std::vector<uint8_t> &certificate, uint32_t property)
{
	const std::lock_guard guard(lock);
	const auto known = values.find(certificate);
	if (known == values.end() || !known->second.contains(property))
		return {};
	return known->second.at(property);
}

std::shared_ptr<EVP_PKEY> CertificateProperties::key(const std::vector<uint8_t> &certificate)
{
	const std::lock_guard guard(lock);
	const auto known = keys.find(certificate);
	return known == keys.end() ? nullptr : known->second;
}

uint32_t place_in_store(std::vector<Encoding> &held, const Encoding &encoded, uint32_t disposition, const std::function<bool(const Encoding &)> &same,
	const std::function<bool(const Encoding &)> &newer, Encoding &kept)
{
	constexpr uint32_t add_new = 1, use_existing = 2, add_always = 4, add_newer = 6, add_newer_inherit = 7;
	if (!disposition || disposition > add_newer_inherit)
		return 0x80070057;
	const auto found = disposition == add_always ? held.end() : std::find_if(held.begin(), held.end(), same);
	kept = encoded;
	if (found == held.end())
		held.push_back(encoded);
	else if (disposition == use_existing)
		kept = *found;
	else if (disposition == add_new || (disposition >= add_newer && !newer(*found)))
		return 0x80092005;
	else
		*found = encoded;
	return 0;
}

uint64_t serve(const ApiRegistry &registry, ApiCall &call, std::string_view name, std::vector<uint64_t> arguments)
{
	const auto found = registry.find(name);
	if (!found)
		return 0;
	auto inner = call.with(std::move(arguments));
	found->second(inner);
	return inner.result;
}

uint64_t now_ticks()
{
	const auto now = std::chrono::system_clock::now().time_since_epoch();
	return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count() / 100) + 116444736000000000ULL;
}

uint64_t filetime_of(const ASN1_TIME *time)
{
	if (!time)
		return 0;
	int days = 0, seconds = 0;
	ASN1_TIME *unix_epoch = ASN1_TIME_set(nullptr, 0);
	if (!unix_epoch || !ASN1_TIME_diff(&days, &seconds, unix_epoch, time)) {
		ASN1_STRING_free(unix_epoch);
		return 0;
	}
	ASN1_STRING_free(unix_epoch);
	const int64_t unix_seconds = int64_t(days) * 86400 + seconds;
	return uint64_t(unix_seconds + 11644473600LL) * 10000000ULL;
}

std::vector<uint8_t> KeyProvider::packed() const
{
	std::vector<uint8_t> bytes;
	for (const uint32_t word : {type, flags, use, uint32_t(container.size())})
		bytes.insert(bytes.end(), reinterpret_cast<const uint8_t *>(&word), reinterpret_cast<const uint8_t *>(&word) + 4);
	const auto text = container + provider;
	bytes.insert(bytes.end(), reinterpret_cast<const uint8_t *>(text.data()), reinterpret_cast<const uint8_t *>(text.data() + text.size()));
	return bytes;
}

std::optional<KeyProvider> KeyProvider::unpacked(const std::vector<uint8_t> &bytes)
{
	if (bytes.size() < 16)
		return std::nullopt;
	uint32_t words[4];
	std::memcpy(words, bytes.data(), 16);
	std::u16string text((bytes.size() - 16) / 2, 0);
	std::memcpy(text.data(), bytes.data() + 16, text.size() * 2);
	return KeyProvider{text.substr(0, words[3]), text.substr(words[3]), words[0], words[1], words[2]};
}

CertificateProperties &certificate_properties()
{
	static CertificateProperties properties;
	return properties;
}

X509Pointer parse_certificate(std::span<const uint8_t> bytes)
{
	const unsigned char *at = bytes.data();
	return X509Pointer(d2i_X509(nullptr, &at, long(bytes.size())), X509_free);
}

std::vector<uint8_t> certificate_encoding(ApiCall &call, uint64_t certificate)
{
	const size_t width = call.pointer_width();
	return call.read(call.load_pointer(certificate + width), call.load<uint32_t>(certificate + 2 * width));
}

std::vector<uint8_t> blob_bytes(ApiCall &call, uint64_t blob)
{
	const auto size = blob ? call.load<uint32_t>(blob) : 0;
	return size ? call.read(call.load_pointer(blob + call.pointer_width()), size) : std::vector<uint8_t>();
}

std::vector<uint8_t> der_value(uint8_t tag, std::span<const uint8_t> content)
{
	std::vector<uint8_t> bytes{tag};
	if (content.size() < 0x80) {
		bytes.push_back(uint8_t(content.size()));
	} else {
		std::vector<uint8_t> length;
		for (size_t value = content.size(); value; value >>= 8)
			length.insert(length.begin(), uint8_t(value));
		bytes.push_back(uint8_t(0x80 | length.size()));
		bytes.insert(bytes.end(), length.begin(), length.end());
	}
	bytes.insert(bytes.end(), content.begin(), content.end());
	return bytes;
}

std::vector<uint8_t> der_identifier(const std::string &text)
{
	const std::unique_ptr<ASN1_OBJECT, decltype(&ASN1_OBJECT_free)> object(OBJ_txt2obj(text.c_str(), 1), ASN1_OBJECT_free);
	return object ? der_encoding(i2d_ASN1_OBJECT, object.get()) : std::vector<uint8_t>();
}

std::vector<uint8_t> encoded_public_key(ApiCall &call, uint64_t information)
{
	const size_t width = call.pointer_width();
	auto algorithm = der_identifier(call.narrow(call.load_pointer(information), 80));
	if (algorithm.empty())
		return {};
	const auto parameters = blob_bytes(call, information + width), key = blob_bytes(call, information + 3 * width);
	algorithm.insert(algorithm.end(), parameters.begin(), parameters.end());
	std::vector<uint8_t> bits{uint8_t(call.load<uint32_t>(information + 5 * width))};
	bits.insert(bits.end(), key.begin(), key.end());
	auto content = der_value(0x30, algorithm);
	const auto encoded = der_value(0x03, bits);
	content.insert(content.end(), encoded.begin(), encoded.end());
	return der_value(0x30, content);
}

std::vector<uint8_t> rsa_private_blob(EVP_PKEY *key, bool signing)
{
	const int bits = EVP_PKEY_get_base_id(key) == EVP_PKEY_RSA ? EVP_PKEY_get_bits(key) : 0;
	if (bits <= 0 || bits % 16)
		return {};
	const size_t length = size_t(bits) / 8, half = length / 2;
	const auto exponent = number_bytes(key, OSSL_PKEY_PARAM_RSA_E, 4);
	std::vector<uint8_t> blob{7, 2, 0, 0, 0, uint8_t(signing ? 0x24 : 0xa4), 0, 0, 'R', 'S', 'A', '2'};
	for (int shift = 0; shift < 32; shift += 8)
		blob.push_back(uint8_t(bits >> shift));
	blob.insert(blob.end(), exponent.begin(), exponent.end());
	for (const auto &[name, size] : {std::pair<const char *, size_t>{OSSL_PKEY_PARAM_RSA_N, length}, {OSSL_PKEY_PARAM_RSA_FACTOR1, half}, {OSSL_PKEY_PARAM_RSA_FACTOR2, half},
			{OSSL_PKEY_PARAM_RSA_EXPONENT1, half}, {OSSL_PKEY_PARAM_RSA_EXPONENT2, half}, {OSSL_PKEY_PARAM_RSA_COEFFICIENT1, half}, {OSSL_PKEY_PARAM_RSA_D, length}}) {
		const auto number = number_bytes(key, name, size);
		if (number.empty())
			return {};
		blob.insert(blob.end(), number.begin(), number.end());
	}
	return exponent.empty() ? std::vector<uint8_t>() : blob;
}

void answer_sized(ApiCall &call, uint64_t buffer, uint64_t size, std::span<const uint8_t> bytes)
{
	const uint32_t capacity = call.load<uint32_t>(size);
	call.store<uint32_t>(size, uint32_t(bytes.size()));
	if (buffer && capacity < bytes.size()) {
		call.fail(error_more_data);
		return;
	}
	if (buffer)
		call.write(buffer, bytes);
	call.ret(1);
}

namespace {

void register_comparisons(ApiRegistry &registry)
{
	// CertVerifyTimeValidity(time, information): -1 before the certificate is valid, 1 after, 0 while it is.
	registry.add("CertVerifyTimeValidity", 2, [](ApiCall &call) {
		const InfoLayout layout(call.pointer_width());
		const uint64_t at = call[0] ? call.load<uint64_t>(call[0]) : now_ticks();
		call.ret(at < call.load<uint64_t>(call[1] + layout.not_before) ? uint64_t(-1) : at > call.load<uint64_t>(call[1] + layout.not_after) ? 1 : 0);
	});
	registry.add("CertVerifyValidityNesting", 2, [](ApiCall &call) {
		const InfoLayout layout(call.pointer_width());
		call.ret(call.load<uint64_t>(call[0] + layout.not_before) >= call.load<uint64_t>(call[1] + layout.not_before) &&
			call.load<uint64_t>(call[0] + layout.not_after) <= call.load<uint64_t>(call[1] + layout.not_after));
	});
	registry.add("CertCompareCertificateName", 3, [](ApiCall &call) { call.ret(blob_bytes(call, call[1]) == blob_bytes(call, call[2])); });
	registry.add("CertCompareIntegerBlob", 2, [](ApiCall &call) { call.ret(same_number(blob_bytes(call, call[0]), blob_bytes(call, call[1]))); });
	// Two certificates are the same one when the same issuer gave them the same serial number.
	registry.add("CertCompareCertificate", 3, [](ApiCall &call) {
		const InfoLayout layout(call.pointer_width());
		call.ret(blob_bytes(call, call[1] + layout.issuer) == blob_bytes(call, call[2] + layout.issuer) &&
			same_number(blob_bytes(call, call[1] + layout.serial), blob_bytes(call, call[2] + layout.serial)));
	});
	registry.add("CertComparePublicKeyInfo", 3, [](ApiCall &call) {
		const size_t width = call.pointer_width();
		call.ret(blob_bytes(call, call[1] + 3 * width) == blob_bytes(call, call[2] + 3 * width));
	});
	registry.add("CertGetPublicKeyLength", 2, [](ApiCall &call) {
		const auto key = issuer_key(call, 1, call[1]);
		if (key)
			call.ret(uint32_t(EVP_PKEY_get_bits(key.get())));
		else
			call.fail(error_bad_encoding);
	});
	registry.add("CertFindExtension", 3, [](ApiCall &call) {
		const auto found = call[0] ? find_extension(call, call.narrow(call[0], 128), call.u32(1), call[2]) : 0;
		if (found)
			call.ret(found);
		else
			call.fail(error_not_found);
	});
	// CertGetIntendedKeyUsage(encoding, information, use, size): the bits of the key usage extension, the rest of the buffer cleared.
	registry.add("CertGetIntendedKeyUsage", 4, [](ApiCall &call) {
		const size_t width = call.pointer_width();
		const InfoLayout layout(width);
		std::vector<uint8_t> use(call.u32(3));
		if (!use.empty())
			call.write(call[2], use);
		const auto found = find_extension(call, "2.5.29.15", call.load<uint32_t>(call[1] + layout.extension_count), call.load_pointer(call[1] + layout.extensions));
		if (!found) {
			call.fail(0);
			return;
		}
		// A short BIT STRING: the tag, the length, the count of unused bits and the bits.
		const auto encoded = blob_bytes(call, found + ExtensionLayout(width).value);
		if (encoded.size() < 3 || encoded[0] != 3 || encoded[1] != encoded.size() - 2) {
			call.fail(error_bad_encoding);
			return;
		}
		std::copy_n(encoded.begin() + 3, std::min(use.size(), encoded.size() - 3), use.begin());
		if (!use.empty())
			call.write(call[2], use);
		call.ret(1);
	});
	const auto verify = [](ApiCall &call, std::span<const uint8_t> encoded, const Key &key) {
		const auto genuine = key ? signed_by(encoded, key.get()) : std::nullopt;
		if (genuine.value_or(false))
			call.ret(1);
		else
			call.fail(genuine ? error_bad_signature : error_bad_encoding);
	};
	registry.add("CryptVerifyCertificateSignature", 5, [verify](ApiCall &call) { verify(call, call.read(call[2], call.u32(3)), issuer_key(call, 1, call[4])); });
	// CryptVerifyCertificateSignatureEx(provider, encoding, subject type, subject, issuer type, issuer, flags, extra). A subject is a blob or
	// a context, which both kinds of context lay out alike; without an issuer it is checked against its own key.
	registry.add("CryptVerifyCertificateSignatureEx", 8, [verify](ApiCall &call) {
		constexpr uint32_t blob = 1, list = 3, by_nobody = 4;
		const uint32_t kind = call.u32(2), issuer = call.u32(4);
		if (!kind || kind > list || !issuer || issuer > by_nobody || !call[3]) {
			call.fail(error_invalid_parameter);
			return;
		}
		const auto encoded = kind == blob ? blob_bytes(call, call[3]) : certificate_encoding(call, call[3]);
		const auto own = parse_certificate(encoded);
		verify(call, encoded, issuer != by_nobody ? issuer_key(call, issuer, call[5]) : own ? shared_key(X509_get_pubkey(own.get())) : Key());
	});
}

constexpr uint32_t property_uses = 9;

// The uses a program gave a certificate as a property, encoded as the extension is.
std::optional<std::vector<std::string>> given_uses(const Encoding &certificate)
{
	const auto encoded = certificate_properties().value(certificate, property_uses);
	const unsigned char *at = encoded.data();
	const std::unique_ptr<EXTENDED_KEY_USAGE, decltype(&EXTENDED_KEY_USAGE_free)> uses(
		encoded.empty() ? nullptr : d2i_EXTENDED_KEY_USAGE(nullptr, &at, long(encoded.size())), EXTENDED_KEY_USAGE_free);
	return uses ? std::optional(use_names(uses.get())) : std::nullopt;
}

void give_uses(const Encoding &certificate, const std::vector<std::string> &uses)
{
	std::vector<uint8_t> content;
	for (const auto &use : uses) {
		const auto encoded = der_identifier(use);
		content.insert(content.end(), encoded.begin(), encoded.end());
	}
	auto &properties = certificate_properties();
	const std::lock_guard guard(properties.lock);
	properties.values[certificate][property_uses] = der_value(0x30, content);
}

// The uses both lists allow; one that is not there allows them all.
std::optional<std::vector<std::string>> common_uses(const std::optional<std::vector<std::string>> &first, const std::optional<std::vector<std::string>> &second)
{
	if (!first || !second)
		return first ? first : second;
	std::vector<std::string> both;
	std::copy_if(first->begin(), first->end(), std::back_inserter(both), [&](const std::string &use) { return std::find(second->begin(), second->end(), use) != second->end(); });
	return both;
}

void register_key_uses(ApiRegistry &registry)
{
	// CertGetEnhancedKeyUsage(certificate, flags, usage, size): the uses the certificate's extension and property allow. One that names none is
	// good for all of them, which is told by an empty list and CRYPT_E_NOT_FOUND.
	registry.add("CertGetEnhancedKeyUsage", 4, [](ApiCall &call) {
		constexpr uint32_t extension_only = 2, property_only = 4;
		const uint32_t flags = call.u32(1);
		if (!call[0] || !call[3] || (flags & extension_only && flags & property_only)) {
			call.fail(error_invalid_parameter);
			return;
		}
		const size_t width = call.pointer_width();
		const auto encoded = certificate_encoding(call, call[0]);
		const auto certificate = parse_certificate(encoded);
		const auto uses = common_uses(flags & property_only ? std::nullopt : key_uses(certificate.get()), flags & extension_only ? std::nullopt : given_uses(encoded));
		if (!uses && flags & (extension_only | property_only)) {
			call.fail(error_not_found);
			return;
		}
		const size_t count = uses ? uses->size() : 0;
		std::vector<uint8_t> image(2 * width + count * width);
		const uint32_t total = uint32_t(count);
		const uint64_t array = count && call[2] ? call[2] + 2 * width : 0;
		std::memcpy(image.data(), &total, 4);
		std::memcpy(image.data() + width, &array, width);
		for (size_t index = 0; index < count; ++index) {
			const auto &text = uses->at(index);
			const uint64_t name = call[2] + image.size();
			std::memcpy(image.data() + (2 + index) * width, &name, width);
			image.insert(image.end(), text.c_str(), text.c_str() + text.size() + 1);
		}
		call.set_last_error(uses ? 0 : error_not_found);
		answer_sized(call, call[2], call[3], image);
	});
	registry.add("CertSetEnhancedKeyUsage", 2, [](ApiCall &call) {
		if (!call[0]) {
			call.fail(error_invalid_parameter);
			return;
		}
		const size_t width = call.pointer_width();
		const auto encoded = certificate_encoding(call, call[0]);
		if (call[1]) {
			std::vector<std::string> uses;
			for (uint32_t index = 0; index < call.load<uint32_t>(call[1]); ++index)
				uses.push_back(call.narrow(call.load_pointer(call.load_pointer(call[1] + width) + index * width), 128));
			give_uses(encoded, uses);
		} else {
			auto &properties = certificate_properties();
			const std::lock_guard guard(properties.lock);
			properties.values[encoded].erase(property_uses);
		}
		call.ret(1);
	});
	for (const bool adding : {true, false})
		registry.add(adding ? "CertAddEnhancedKeyUsageIdentifier" : "CertRemoveEnhancedKeyUsageIdentifier", 2, [adding](ApiCall &call) {
			if (!call[0] || !call[1]) {
				call.fail(error_invalid_parameter);
				return;
			}
			const auto encoded = certificate_encoding(call, call[0]);
			const auto use = call.narrow(call[1], 128);
			auto uses = given_uses(encoded).value_or(std::vector<std::string>());
			std::erase(uses, use);
			if (adding)
				uses.push_back(use);
			give_uses(encoded, uses);
			call.ret(1);
		});
	// CertGetValidUsages(count, certificates, uses, names, size): what every one of the certificates may be used for, or -1 for anything.
	registry.add("CertGetValidUsages", 5, [](ApiCall &call) {
		const size_t width = call.pointer_width();
		std::optional<std::vector<std::string>> uses;
		for (uint32_t index = 0; index < call.u32(0); ++index) {
			const auto encoded = certificate_encoding(call, call.load_pointer(call[1] + index * width));
			uses = common_uses(uses, common_uses(key_uses(parse_certificate(encoded).get()), given_uses(encoded)));
		}
		call.store<uint32_t>(call[2], uses ? uint32_t(uses->size()) : ~0U);
		std::vector<uint8_t> image(uses ? uses->size() * width : 0);
		for (size_t index = 0; uses && index < uses->size(); ++index) {
			const auto &text = uses->at(index);
			const uint64_t name = call[3] + image.size();
			std::memcpy(image.data() + index * width, &name, width);
			image.insert(image.end(), text.c_str(), text.c_str() + text.size() + 1);
		}
		answer_sized(call, call[3], call[4], image);
	});
}

void register_stores(ApiRegistry &registry, KernelContext &context)
{
	auto &objects = context.objects;
	registry.add("CertAddStoreToCollection", 4, [&objects](ApiCall &call) {
		const auto collection = objects.object_as<CertificateStore>(call[0]), member = objects.object_as<CertificateStore>(call[1]);
		if (!collection || !member || collection == member) {
			call.fail(error_invalid_handle);
			return;
		}
		collection->members.push_back(member);
		call.ret(1);
	});
	registry.add("CertRemoveStoreFromCollection", 2, [&objects](ApiCall &call) {
		const auto collection = objects.object_as<CertificateStore>(call[0]), member = objects.object_as<CertificateStore>(call[1]);
		if (collection && member)
			if (const auto at = std::find(collection->members.begin(), collection->members.end(), member); at != collection->members.end())
				collection->members.erase(at);
	});
	// A store changes only when the program changes it, so there is nothing to synchronize or to write out.
	registry.add("CertControlStore", 4, [&objects](ApiCall &call) {
		if (!objects.object_as<CertificateStore>(call[0]))
			call.fail(error_invalid_handle);
		else if (!call.u32(2) || call.u32(2) > 5)
			call.fail(error_invalid_parameter);
		else
			call.ret(1);
	});
	// The context is released whether or not its store still holds the certificate.
	registry.add("CertDeleteCertificateFromStore", 1, [&objects, &registry](ApiCall &call) {
		if (!call[0]) {
			call.ret(1);
			return;
		}
		if (const auto store = objects.object_as<CertificateStore>(call.load_pointer(call[0] + 4 * call.pointer_width())))
			store->remove(certificate_encoding(call, call[0]));
		serve(registry, call, "CertFreeCertificateContext", {call[0]});
		call.ret(1);
	});
	// No store holds a trust list.
	for (const auto &[name, count] : {std::pair<const char *, uint32_t>{"CertEnumCTLsInStore", 2}, {"CertFindCTLInStore", 6}})
		registry.add(name, count, [&objects](ApiCall &call) { call.fail(objects.object_as<CertificateStore>(call[0]) ? error_not_found : error_invalid_handle); });
	registry.add("CertFreeCTLContext", 1, [](ApiCall &call) { call.ret(1); });
	// Every chain is built by the default engine, which a null handle names as well.
	registry.add("CertCreateCertificateChainEngine", 2, [](ApiCall &call) {
		if (!call[0] || !call[1]) {
			call.fail(error_invalid_parameter);
			return;
		}
		call.store_pointer(call[1], 1);
		call.ret(1);
	});
	registry.add("CertFreeCertificateChainEngine", 1, [](ApiCall &) {});
	// CertFindChainInStore(store, encoding, flags, type, parameters, previous): the chains of certificates whose private key is here, for one
	// of the issuers and the use that CERT_CHAIN_FIND_BY_ISSUER_PARA names.
	registry.add("CertFindChainInStore", 6, [&objects, &registry](ApiCall &call) {
		const size_t width = call.pointer_width();
		const auto store = objects.object_as<CertificateStore>(call[0]);
		if (!store || call.u32(3) != 1) {
			call.fail(store ? error_invalid_parameter : error_invalid_handle);
			return;
		}
		Layout parameters(width);
		parameters.dword();
		const auto use_at = parameters.pointer();
		parameters.dword();
		parameters.dword();
		const auto count_at = parameters.dword(), issuers_at = parameters.pointer();
		const uint32_t issuers = call[4] ? call.load<uint32_t>(call[4] + count_at) : 0;
		const auto use = call[4] && call.load_pointer(call[4] + use_at) ? call.narrow(call.load_pointer(call[4] + use_at), 128) : std::string();
		const auto certificates = store->all();
		size_t next = 0;
		if (call[5]) {
			const auto simple = call.load_pointer(call.load_pointer(call[5] + 16));
			const auto previous = certificate_encoding(call, call.load_pointer(call.load_pointer(call.load_pointer(simple + 16)) + width));
			next = size_t(std::find(certificates.begin(), certificates.end(), previous) - certificates.begin()) + 1;
			serve(registry, call, "CertFreeCertificateChain", {call[5]});
		}
		const auto scratch = call.lend(std::vector<uint8_t>(width));
		for (; next < certificates.size(); ++next) {
			const auto certificate = parse_certificate(certificates[next]);
			if (!certificate || !certificate_properties().key(certificates[next]))
				continue;
			const auto issuer = der_encoding(i2d_X509_NAME, X509_get_issuer_name(certificate.get()));
			bool wanted = !issuers;
			for (uint32_t index = 0; index < issuers && !wanted; ++index)
				wanted = blob_bytes(call, call.load_pointer(call[4] + issuers_at) + index * 2 * width) == issuer;
			if (const auto uses = key_uses(certificate.get()); wanted && uses && !use.empty())
				wanted = std::find(uses->begin(), uses->end(), use) != uses->end();
			if (!wanted)
				continue;
			constexpr uint32_t find_existing = 13 << 16;
			const auto leaf = serve(registry, call, "CertCreateCertificateContext", {1, call.lend(certificates[next]), certificates[next].size()});
			const auto own = leaf ? serve(registry, call, "CertFindCertificateInStore", {call[0], 1, 0, find_existing, leaf, 0}) : 0;
			const bool built = own && serve(registry, call, "CertGetCertificateChain", {0, own, 0, call[0], 0, 0, 0, scratch});
			for (const auto held : {leaf, own})
				if (held)
					serve(registry, call, "CertFreeCertificateContext", {held});
			if (built) {
				call.ret(call.load_pointer(scratch));
				return;
			}
		}
		call.fail(error_not_found);
	});
}
// CRYPT_KEY_PROV_INFO: the container and the provider of a certificate's private key, their type and flags, and which of its keys it is.
struct KeyProvider {
	std::u16string container, provider;
	uint32_t type = 1, flags = 0, use = 1;

	std::vector<uint8_t> packed() const
	{
		std::vector<uint8_t> bytes;
		for (const uint32_t word : {type, flags, use, uint32_t(container.size())})
			bytes.insert(bytes.end(), reinterpret_cast<const uint8_t *>(&word), reinterpret_cast<const uint8_t *>(&word) + 4);
		const auto text = container + provider;
		bytes.insert(bytes.end(), reinterpret_cast<const uint8_t *>(text.data()), reinterpret_cast<const uint8_t *>(text.data() + text.size()));
		return bytes;
	}
	static std::optional<KeyProvider> unpacked(const std::vector<uint8_t> &bytes)
	{
		if (bytes.size() < 16)
			return std::nullopt;
		uint32_t words[4];
		std::memcpy(words, bytes.data(), 16);
		std::u16string text((bytes.size() - 16) / 2, 0);
		std::memcpy(text.data(), bytes.data() + 16, text.size() * 2);
		return KeyProvider{text.substr(0, words[3]), text.substr(words[3]), words[0], words[1], words[2]};
	}
};

// Puts the private key that came with a certificate in a container of its own, where the program finds it by the certificate's provider
// information, and hands a provider that has it open; zero when the key is no RSA one.
uint64_t open_container(const ApiRegistry &registry, ApiCall &call, EVP_PKEY *key, const KeyProvider &named)
{
	constexpr uint32_t new_key_set = 8;
	const size_t width = call.pointer_width();
	const auto text = [&call](const std::u16string &value) {
		std::vector<uint8_t> bytes((value.size() + 1) * 2);
		std::memcpy(bytes.data(), value.data(), value.size() * 2);
		return call.lend(std::move(bytes));
	};
	const auto out = call.lend(std::vector<uint8_t>(width)), container = text(named.container);
	if (serve(registry, call, "CryptAcquireContextW", {out, container, 0, named.type, 0}))
		return call.load_pointer(out);
	const auto blob = key ? rsa_private_blob(key, false) : std::vector<uint8_t>();
	if (blob.empty() || !serve(registry, call, "CryptAcquireContextW", {out, container, 0, named.type, new_key_set}))
		return 0;
	const auto provider = call.load_pointer(out);
	if (serve(registry, call, "CryptImportKey", {provider, call.lend(blob), blob.size(), 0, 0, out}))
		serve(registry, call, "CryptDestroyKey", {call.load_pointer(out)});
	return provider;
}

void register_properties(ApiRegistry &registry)
{
	// CertSetCertificateContextProperty(certificate, property, flags, value): handles and provider information have structures of their own,
	// every other property is a blob. Without a value the property goes.
	registry.add("CertSetCertificateContextProperty", 4, [](ApiCall &call) {
		const size_t width = call.pointer_width();
		const uint32_t property = call.u32(1);
		if (!call[0] || !property || property == property_key_use || property > 0xffff) {
			call.fail(error_invalid_parameter);
			return;
		}
		std::vector<uint8_t> value;
		if (call[3] && property == property_key_provider) {
			const auto text = [&](size_t at) { return call.load_pointer(call[3] + at) ? call.wide(call.load_pointer(call[3] + at)) : std::u16string(); };
			// The number and the address of the provider's parameters lie before the use.
			const size_t numbers = 2 * width, use = numbers + (width == 4 ? 16 : 24);
			value = KeyProvider{text(0), text(width), call.load<uint32_t>(call[3] + numbers), call.load<uint32_t>(call[3] + numbers + 4), call.load<uint32_t>(call[3] + use)}.packed();
		} else if (call[3] && (property == property_key_handle || property == property_key_context)) {
			const bool whole = property == property_key_context;
			const uint64_t handle = call.load_pointer(call[3] + (whole ? width : 0));
			const uint32_t use = whole ? call.load<uint32_t>(call[3] + 2 * width) : 0;
			value.resize(12);
			std::memcpy(value.data(), &handle, 8);
			std::memcpy(value.data() + 8, &use, 4);
		} else if (call[3]) {
			value = blob_bytes(call, call[3]);
		}
		auto &properties = certificate_properties();
		const std::lock_guard guard(properties.lock);
		auto &known = properties.values[certificate_encoding(call, call[0])];
		const uint32_t place = property == property_key_handle ? property_key_context : property;
		if (call[3])
			known[place] = std::move(value);
		else
			known.erase(place);
		call.ret(1);
	});
	registry.wrap("CertGetCertificateContextProperty", 4, [](ApiCall &call, const ApiHandler &previous) {
		const uint32_t property = call.u32(1);
		if (!call[0] || !call[3] || (property != property_key_handle && property != property_key_provider && property != property_key_context && property != property_key_use)) {
			previous(call);
			return;
		}
		const size_t width = call.pointer_width();
		const auto encoded = certificate_encoding(call, call[0]);
		const auto context = certificate_properties().value(encoded, property_key_context);
		const auto provider = KeyProvider::unpacked(certificate_properties().value(encoded, property_key_provider));
		std::vector<uint8_t> image;
		if (property == property_key_provider && provider) {
			const size_t fixed = 2 * width + (width == 4 ? 20 : 32);
			image.resize(fixed + (provider->container.size() + provider->provider.size() + 2) * 2);
			const uint64_t container = call[2] + fixed, name = container + (provider->container.size() + 1) * 2;
			std::memcpy(image.data(), &container, width);
			std::memcpy(image.data() + width, &name, width);
			std::memcpy(image.data() + 2 * width, &provider->type, 4);
			std::memcpy(image.data() + 2 * width + 4, &provider->flags, 4);
			std::memcpy(image.data() + 2 * width + (width == 4 ? 16 : 24), &provider->use, 4);
			std::memcpy(image.data() + fixed, provider->container.data(), provider->container.size() * 2);
			std::memcpy(image.data() + (name - call[2]), provider->provider.data(), provider->provider.size() * 2);
		} else if (property == property_key_use && (provider || context.size() == 12)) {
			image.resize(4);
			std::memcpy(image.data(), provider ? reinterpret_cast<const uint8_t *>(&provider->use) : context.data() + 8, 4);
		} else if (property == property_key_handle && context.size() == 12) {
			image.assign(context.begin(), context.begin() + ptrdiff_t(width));
		} else if (property == property_key_context && context.size() == 12) {
			const uint32_t size = uint32_t(3 * width);
			image.resize(size);
			std::memcpy(image.data(), &size, 4);
			std::memcpy(image.data() + width, context.data(), width);
			std::memcpy(image.data() + 2 * width, context.data() + 8, 4);
		} else {
			call.fail(error_not_found);
			return;
		}
		answer_sized(call, call[2], call[3], image);
	});
	registry.add("CertEnumCertificateContextProperties", 2, [](ApiCall &call) {
		auto &properties = certificate_properties();
		const std::lock_guard guard(properties.lock);
		const auto known = properties.values.find(certificate_encoding(call, call[0]));
		if (known == properties.values.end())
			return;
		const auto next = known->second.upper_bound(call.u32(1));
		call.ret(next == known->second.end() ? 0 : next->first);
	});
	// CryptAcquireCertificatePrivateKey(certificate, flags, parameters, provider, use, whether the caller releases it): the provider with
	// the certificate's private key. Keys live in CryptoAPI providers alone, so a caller that takes only a key of the newer API gets none.
	registry.add("CryptAcquireCertificatePrivateKey", 6, [&registry](ApiCall &call) {
		constexpr uint32_t only_new_keys = 0x40000;
		if (!call[0] || !call[3]) {
			call.fail(error_invalid_parameter);
			return;
		}
		const auto encoded = certificate_encoding(call, call[0]);
		const auto context = certificate_properties().value(encoded, property_key_context);
		const auto provider = KeyProvider::unpacked(certificate_properties().value(encoded, property_key_provider));
		uint64_t handle = 0;
		uint32_t use = 0;
		const bool given = context.size() == 12;
		if (given) {
			std::memcpy(&handle, context.data(), 8);
			std::memcpy(&use, context.data() + 8, 4);
		} else if (provider && !(call.u32(1) & only_new_keys)) {
			handle = open_container(registry, call, certificate_properties().key(encoded).get(), *provider);
			use = provider->use;
		}
		if (!handle) {
			call.fail(error_no_key);
			return;
		}
		call.store_pointer(call[3], handle);
		if (call[4])
			call.store<uint32_t>(call[4], use);
		if (call[5])
			call.store<uint32_t>(call[5], !given);
		call.ret(1);
	});
}

void register_pfx(ApiRegistry &registry, KernelContext &context)
{
	registry.add("PFXIsPFXBlob", 1, [](ApiCall &call) { call.ret(call[0] && parse_pfx(blob_bytes(call, call[0]))); });
	const auto password_at = [](ApiCall &call, uint64_t address) { return address ? to_utf8(call.wide(address, 1024)) : std::string(); };
	registry.add("PFXVerifyPassword", 3, [password_at](ApiCall &call) {
		const auto file = parse_pfx(blob_bytes(call, call[0]));
		call.ret(file && pfx_password(file.get(), password_at(call, call[1])));
	});
	// PFXImportCertStore(file, password, flags): a memory store with the certificates of the file. The one its private key belongs to says
	// which container holds the key.
	registry.add("PFXImportCertStore", 3, [password_at, &context](ApiCall &call) {
		const auto file = parse_pfx(blob_bytes(call, call[0]));
		if (!file) {
			call.fail(error_bad_encoding);
			return;
		}
		const auto password = pfx_password(file.get(), password_at(call, call[1]));
		if (!password) {
			call.fail(error_invalid_password);
			return;
		}
		EVP_PKEY *key = nullptr;
		X509 *leaf = nullptr;
		STACK_OF(X509) *others = nullptr;
		if (PKCS12_parse(file.get(), password->c_str(), &key, &leaf, &others) != 1) {
			call.fail(error_invalid_data);
			return;
		}
		auto store = std::make_shared<CertificateStore>();
		const auto held = shared_key(key);
		auto &properties = certificate_properties();
		if (leaf) {
			const auto encoded = der_encoding(i2d_X509, leaf);
			store->certificates.push_back(encoded);
			const std::lock_guard guard(properties.lock);
			auto &known = properties.values[encoded];
			unsigned char digest[EVP_MAX_MD_SIZE];
			unsigned int size = 0;
			EVP_Digest(encoded.data(), encoded.size(), digest, &size, EVP_sha1(), nullptr);
			std::u16string container = u"{";
			for (unsigned int index = 0; index < size; ++index)
				container += {u"0123456789abcdef"[digest[index] >> 4], u"0123456789abcdef"[digest[index] & 15]};
			if (held) {
				properties.keys[encoded] = held;
				known[property_key_provider] = KeyProvider{container + u"}", u"Microsoft Enhanced Cryptographic Provider v1.0"}.packed();
			}
			int length = 0;
			if (const auto *alias = X509_alias_get0(leaf, &length); alias && length > 0) {
				const auto name = from_utf8(std::string(reinterpret_cast<const char *>(alias), size_t(length))) + u'\0';
				known[property_friendly_name].assign(reinterpret_cast<const uint8_t *>(name.data()), reinterpret_cast<const uint8_t *>(name.data() + name.size()));
			}
			X509_free(leaf);
		}
		for (int index = 0; others && index < sk_X509_num(others); ++index)
			store->certificates.push_back(der_encoding(i2d_X509, sk_X509_value(others, index)));
		sk_X509_pop_free(others, X509_free);
		const auto made = context.objects.add_object(std::move(store));
		if (made.status)
			call.fail(error_not_enough_memory);
		else
			call.ret(made.value);
	});
}

}

void register_certificates_api(ApiRegistry &registry, KernelContext &context)
{
	register_comparisons(registry);
	register_stores(registry, context);
	register_properties(registry);
	register_pfx(registry, context);
}

}
