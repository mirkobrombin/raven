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

void register_import(ApiRegistry &registry, KernelContext &context)
{
	registry.add("PFXIsPFXBlob", 1, [](ApiCall &call) { call.ret(call[0] && parse_pfx(blob_bytes(call, call[0]))); });
	registry.add("PFXVerifyPassword", 3, [](ApiCall &call) {
		const auto file = parse_pfx(blob_bytes(call, call[0]));
		call.ret(file && opening_password(file.get(), password_at(call, call[1])));
	});
	// PFXImportCertStore(file, password, flags): a memory store with the certificates of the file, first those whose private keys came along.
	// These say which container holds the key.
	registry.add("PFXImportCertStore", 3, [&context, &registry](ApiCall &call) {
		constexpr uint32_t not_kept = 0x8000;
		const uint32_t flags = call.u32(2);
		const auto file = parse_pfx(blob_bytes(call, call[0]));
		if (!file) {
			call.fail(error_bad_encoding);
			return;
		}
		const auto password = opening_password(file.get(), password_at(call, call[1]));
		if (!password) {
			call.fail(error_invalid_password);
			return;
		}
		const auto contents = read_pfx(file.get(), *password);
		if (!contents.complete) {
			call.fail(error_invalid_data);
			return;
		}
		auto store = std::make_shared<CertificateStore>();
		std::vector<Encoding> others;
		auto &properties = certificate_properties();
		for (const auto &item : contents.certificates) {
			const auto encoded = der_encoding(i2d_X509, item.certificate.get());
			const auto key = std::find_if(contents.keys.begin(), contents.keys.end(),
				[&](const Key &held) { return X509_check_private_key(item.certificate.get(), held.get()) == 1; });
			const bool keyed = key != contents.keys.end();
			const KeyProvider provider{container_name(encoded), u"Microsoft Enhanced Cryptographic Provider v1.0", 1, flags & machine_key_set};
			{
				const std::lock_guard guard(properties.lock);
				auto &known = properties.values[encoded];
				if (keyed) {
					properties.keys[encoded] = *key;
					known[property_key_provider] = provider.packed();
				}
				if (!item.name.empty()) {
					const auto *name = reinterpret_cast<const uint8_t *>(item.name.c_str());
					known[property_friendly_name].assign(name, name + (item.name.size() + 1) * 2);
				}
			}
			// The key goes into its container at once, where later runs find it by the certificate, unless the program wants it here alone.
			if (const auto opened = keyed && !(flags & not_kept) ? open_container(registry, call, key->get(), provider) : 0)
				serve(registry, call, "CryptReleaseContext", {opened, 0});
			(keyed ? store->certificates : others).push_back(encoded);
		}
		ERR_clear_error();
		store->certificates.insert(store->certificates.end(), others.begin(), others.end());
		const auto made = context.objects.add_object(std::move(store));
		if (made.status)
			call.fail(error_not_enough_memory);
		else
			call.ret(made.value);
	});
}

// The key pair of a PRIVATEKEYBLOB, whose numbers have their least significant byte first.
Key key_from_blob(std::span<const uint8_t> blob)
{
	uint32_t bits = 0, exponent = 0;
	if (blob.size() >= 20) {
		std::memcpy(&bits, blob.data() + 12, 4);
		std::memcpy(&exponent, blob.data() + 16, 4);
	}
	const size_t length = bits / 8, half = bits / 16;
	if (!bits || blob.size() < 20 + 2 * length + 5 * half)
		return {};
	const std::unique_ptr<OSSL_PARAM_BLD, decltype(&OSSL_PARAM_BLD_free)> build(OSSL_PARAM_BLD_new(), OSSL_PARAM_BLD_free);
	std::vector<std::unique_ptr<BIGNUM, decltype(&BN_clear_free)>> numbers;
	bool whole = build && OSSL_PARAM_BLD_push_uint32(build.get(), OSSL_PKEY_PARAM_RSA_E, exponent);
	size_t at = 20;
	for (const auto &[name, size] : {std::pair<const char *, size_t>{OSSL_PKEY_PARAM_RSA_N, length}, {OSSL_PKEY_PARAM_RSA_FACTOR1, half}, {OSSL_PKEY_PARAM_RSA_FACTOR2, half},
			{OSSL_PKEY_PARAM_RSA_EXPONENT1, half}, {OSSL_PKEY_PARAM_RSA_EXPONENT2, half}, {OSSL_PKEY_PARAM_RSA_COEFFICIENT1, half}, {OSSL_PKEY_PARAM_RSA_D, length}}) {
		numbers.emplace_back(BN_lebin2bn(blob.data() + at, int(size), nullptr), BN_clear_free);
		whole = whole && numbers.back() && OSSL_PARAM_BLD_push_BN(build.get(), name, numbers.back().get());
		at += size;
	}
	const std::unique_ptr<OSSL_PARAM, decltype(&OSSL_PARAM_free)> parameters(whole ? OSSL_PARAM_BLD_to_param(build.get()) : nullptr, OSSL_PARAM_free);
	const std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> maker(EVP_PKEY_CTX_new_from_name(nullptr, "RSA", nullptr), EVP_PKEY_CTX_free);
	EVP_PKEY *key = nullptr;
	if (parameters && maker && EVP_PKEY_fromdata_init(maker.get()) == 1)
		EVP_PKEY_fromdata(maker.get(), &key, EVP_PKEY_KEYPAIR, parameters.get());
	return key ? Key(key, EVP_PKEY_free) : Key();
}

// The private key of a certificate: the one that came with it, or the one its container holds.
Key private_key(const ApiRegistry &registry, ApiCall &call, const Encoding &certificate)
{
	constexpr uint32_t private_key_blob = 7;
	if (auto held = certificate_properties().key(certificate))
		return held;
	const auto named = KeyProvider::unpacked(certificate_properties().value(certificate, property_key_provider));
	const auto provider = named ? open_container(registry, call, nullptr, *named) : 0;
	if (!provider)
		return {};
	const auto out = call.lend(std::vector<uint8_t>(call.pointer_width())), size = call.lend(std::vector<uint8_t>(4));
	std::vector<uint8_t> blob;
	if (serve(registry, call, "CryptGetUserKey", {provider, named->use, out})) {
		const auto key = call.load_pointer(out);
		if (serve(registry, call, "CryptExportKey", {key, 0, private_key_blob, 0, 0, size})) {
			const auto room = call.lend(std::vector<uint8_t>(call.load<uint32_t>(size)));
			if (serve(registry, call, "CryptExportKey", {key, 0, private_key_blob, 0, room, size}))
				blob = call.read(room, call.load<uint32_t>(size));
		}
		serve(registry, call, "CryptDestroyKey", {key});
	}
	serve(registry, call, "CryptReleaseContext", {provider, 0});
	return key_from_blob(blob);
}

// Collects what goes into a file: the certificates under one encryption, and each key under its own.
class PfxWriter {
public:
	PfxWriter(Password password, bool modern) : password(std::move(password)), modern(modern) { allow_older_ciphers(); }
	~PfxWriter()
	{
		sk_PKCS12_SAFEBAG_pop_free(certificates, PKCS12_SAFEBAG_free);
		sk_PKCS12_SAFEBAG_pop_free(keys, PKCS12_SAFEBAG_free);
		sk_PKCS7_pop_free(safes, PKCS7_free);
	}
	PfxWriter(const PfxWriter &) = delete;
	PfxWriter &operator=(const PfxWriter &) = delete;

	// The key carries the same number as its certificate.
	void add(X509 *certificate, const std::string &name, EVP_PKEY *key)
	{
		unsigned char number[4] = {uint8_t(++count), uint8_t(count >> 8), uint8_t(count >> 16), uint8_t(count >> 24)};
		if (!name.empty())
			X509_alias_set1(certificate, reinterpret_cast<const unsigned char *>(name.data()), int(name.size()));
		if (key)
			X509_keyid_set1(certificate, number, sizeof number);
		whole = whole && PKCS12_add_cert(&certificates, certificate);
		if (!key)
			return;
		auto *bag = PKCS12_add_key(&keys, key, 0, iterations, cipher(), password.data());
		whole = whole && bag && PKCS12_add_localkeyid(bag, number, sizeof number) &&
			(name.empty() || PKCS12_add_friendlyname_utf8(bag, name.data(), int(name.size())));
	}

	std::vector<uint8_t> written()
	{
		whole = whole && (!certificates || PKCS12_add_safe(&safes, certificates, cipher(), iterations, password.data())) &&
			(!keys || PKCS12_add_safe(&safes, keys, -1, 0, nullptr));
		if (!safes)
			safes = sk_PKCS7_new_null();
		const PfxFile file(whole && safes ? PKCS12_add_safes(safes, 0) : nullptr, PKCS12_free);
		if (!file || !PKCS12_set_mac(file.get(), password.data(), password.size(), nullptr, 0, iterations, modern ? EVP_sha256() : EVP_sha1()))
			return {};
		return der_encoding(i2d_PKCS12, file.get());
	}

private:
	static constexpr int iterations = 2000;

	int cipher() const { return modern ? NID_aes_256_cbc : NID_pbe_WithSHA1And3_Key_TripleDES_CBC; }

	Password password;
	bool modern, whole = true;
	uint32_t count = 0;
	STACK_OF(PKCS12_SAFEBAG) *certificates = nullptr, *keys = nullptr;
	STACK_OF(PKCS7) *safes = nullptr;
};

// PFXExportCertStoreEx(store, file, password, parameter, flags): the certificates of a store, and with EXPORT_PRIVATE_KEYS the keys that
// belong to them. The program may ask to be told of a certificate without a key and of a key that cannot leave.
void export_store(const ApiRegistry &registry, KernelContext &context, ApiCall &call, uint32_t flags)
{
	constexpr uint32_t report_no_key = 1, report_kept_key = 2, export_keys = 4, stronger_encryption = 0x80;
	const auto store = context.objects.object_as<CertificateStore>(call[0]);
	if (!store || !call[1]) {
		call.fail(87);
		return;
	}
	PfxWriter writer(password_at(call, call[2]), flags & stronger_encryption);
	for (const auto &encoded : store->all()) {
		const auto certificate = parse_certificate(encoded);
		if (!certificate)
			continue;
		const auto key = flags & export_keys ? private_key(registry, call, encoded) : Key();
		if (!key && (flags & export_keys)) {
			const bool named = !certificate_properties().value(encoded, property_key_provider).empty();
			if (flags & (named ? report_kept_key : report_no_key)) {
				call.fail(named ? error_bad_key_state : error_not_found);
				return;
			}
		}
		const auto label = certificate_properties().value(encoded, property_friendly_name);
		std::u16string name(label.size() / 2, 0);
		std::memcpy(name.data(), label.data(), name.size() * 2);
		writer.add(certificate.get(), to_utf8(name.substr(0, name.find(u'\0'))), key.get());
	}
	const auto file = writer.written();
	ERR_clear_error();
	if (file.empty())
		call.fail(error_invalid_data);
	else
		answer_sized(call, call.load_pointer(call[1] + call.pointer_width()), call[1], file);
}

}

void register_pfx_api(ApiRegistry &registry, KernelContext &context)
{
	register_import(registry, context);
	registry.add("PFXExportCertStoreEx", 5, [&registry, &context](ApiCall &call) { export_store(registry, context, call, call.u32(4)); });
	registry.add("PFXExportCertStore", 4, [&registry, &context](ApiCall &call) { export_store(registry, context, call, call.u32(3)); });
}

}
