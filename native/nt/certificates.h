#pragma once

// What the certificate functions of crypt32 share: the stores, the properties of certificates and the layout of Windows' structures.

#include "kernel_context.h"

#include <openssl/evp.h>
#include <openssl/x509.h>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace raven {

using X509Pointer = std::unique_ptr<X509, decltype(&X509_free)>;

// The bytes of an ASN.1 string. OpenSSL 4 makes the structure opaque, so they are read through the accessors.
inline std::vector<uint8_t> asn1_bytes(const ASN1_STRING *value)
{
	const unsigned char *data = value ? ASN1_STRING_get0_data(value) : nullptr;
	return data ? std::vector<uint8_t>(data, data + ASN1_STRING_length(value)) : std::vector<uint8_t>();
}

template<typename Encode, typename Value>
std::vector<uint8_t> der_encoding(Encode encode, Value *value)
{
	const int length = encode(value, nullptr);
	std::vector<uint8_t> bytes(length > 0 ? size_t(length) : 0);
	unsigned char *at = bytes.data();
	if (length > 0)
		encode(value, &at);
	return bytes;
}

using Encoding = std::vector<uint8_t>;

// A certificate store: the encoded certificates and revocation lists it holds, in the order they were added, and for a collection the
// stores it gathers.
class CertificateStore : public KernelObject {
public:
	std::vector<Encoding> certificates, lists;
	std::vector<std::shared_ptr<CertificateStore>> members;
	// What CertSetStoreProperty gave the store itself.
	std::map<uint32_t, std::vector<uint8_t>> properties;
	// The file a store was opened from when the program asked for its changes there, the form it is written in and what it holds now.
	std::u16string file;
	uint32_t file_form = 1;
	std::vector<uint8_t> written;
	// A system store writes every change where it is kept, and reads there what other programs changed.
	std::function<void(const CertificateStore &)> keep;
	std::function<void(CertificateStore &)> reread;
	bool read_only = false;

	void changed() const
	{
		if (keep)
			keep(*this);
	}
	// Its own certificates, or revocation lists, and then those of its members.
	std::vector<Encoding> all() const { return gather(&CertificateStore::certificates); }
	std::vector<Encoding> all_lists() const { return gather(&CertificateStore::lists); }
	bool remove(const Encoding &certificate) { return drop(&CertificateStore::certificates, certificate); }
	bool remove_list(const Encoding &list) { return drop(&CertificateStore::lists, list); }

private:
	std::vector<Encoding> gather(std::vector<Encoding> CertificateStore::*kind) const
	{
		auto found = this->*kind;
		for (const auto &member : members)
			for (auto &encoded : member->gather(kind))
				found.push_back(std::move(encoded));
		return found;
	}
	bool drop(std::vector<Encoding> CertificateStore::*kind, const Encoding &encoded)
	{
		auto &held = this->*kind;
		if (const auto at = std::find(held.begin(), held.end(), encoded); at != held.end()) {
			held.erase(at);
			changed();
			return true;
		}
		return std::any_of(members.begin(), members.end(), [&](const auto &member) { return member->drop(kind, encoded); });
	}
};

// The properties a program gave certificates, and the private keys that came with them. A certificate is known by its encoding, so every
// context of it shares them for as long as the process runs.
struct CertificateProperties {
	std::mutex lock;
	std::map<std::vector<uint8_t>, std::map<uint32_t, std::vector<uint8_t>>> values;
	std::map<std::vector<uint8_t>, std::shared_ptr<EVP_PKEY>> keys;

	std::vector<uint8_t> value(const std::vector<uint8_t> &certificate, uint32_t property);
	std::shared_ptr<EVP_PKEY> key(const std::vector<uint8_t> &certificate);
};
CertificateProperties &certificate_properties();

// Lays a structure out in the guest's memory with the natural alignment of its fields: pointers are as wide as the program's.
class Layout {
public:
	explicit Layout(size_t width) : width(width) {}
	size_t reserve(size_t size, size_t alignment)
	{
		offset = (offset + alignment - 1) / alignment * alignment;
		const auto at = offset;
		offset += size;
		return at;
	}
	size_t dword() { return reserve(4, 4); }
	size_t pointer() { return reserve(width, width); }
	// A CRYPT_*_BLOB, or any structure of its own that opens with a DWORD and holds a pointer: it starts where a pointer could, so after
	// a DWORD a 64-bit program finds it at the next 8 bytes. The offsets of its size and of its data.
	std::pair<size_t, size_t> blob()
	{
		reserve(0, width);
		const auto size_at = dword();
		return {size_at, pointer()};
	}
	size_t size() const { return (offset + width - 1) / width * width; }
	const size_t width;

private:
	size_t offset = 0;
};

// CRYPT_KEY_PROV_INFO: the container and the provider of a certificate's private key, their type and flags, and which of its keys it is.
struct KeyProvider {
	std::u16string container, provider;
	uint32_t type = 1, flags = 0, use = 1;

	std::vector<uint8_t> packed() const;
	static std::optional<KeyProvider> unpacked(const std::vector<uint8_t> &bytes);
};

// An element as serialized stores hold it: behind the properties it has, each with its number, its length and its bytes.
struct StoreElement {
	uint32_t kind;
	Encoding encoded;
	std::map<uint32_t, std::vector<uint8_t>> properties;
};
std::vector<uint8_t> written_element(uint32_t kind, const Encoding &encoded);
// The elements up to the closing one; nothing for bytes that are cut short.
std::optional<std::vector<StoreElement>> read_elements(std::span<const uint8_t> bytes);
// Gives the certificate or list of an element its properties.
void keep_properties(const StoreElement &element);

// Whether a program added an authority to the root store and it has been taken away since.
bool withdrawn_root(const Encoding &certificate);

// Puts an encoding among those of a store the way CERT_STORE_ADD_* asks: `same` tells whether one of them is the same element, and `newer`
// whether the new one is later than it. The error, or zero with the encoding the store holds in `kept`.
uint32_t place_in_store(std::vector<Encoding> &held, const Encoding &encoded, uint32_t disposition, const std::function<bool(const Encoding &)> &same,
	const std::function<bool(const Encoding &)> &newer, Encoding &kept);
// Serves a call through another function of the registry.
uint64_t serve(const ApiRegistry &registry, ApiCall &call, std::string_view name, std::vector<uint64_t> arguments);
// A time of a certificate as a FILETIME, zero for none, and the present one.
uint64_t filetime_of(const ASN1_TIME *time);
uint64_t now_ticks();
// The certificate in an encoding, or null.
X509Pointer parse_certificate(std::span<const uint8_t> bytes);
// The encoding of the certificate a CERT_CONTEXT holds.
std::vector<uint8_t> certificate_encoding(ApiCall &call, uint64_t certificate);
// The bytes a CRYPT_*_BLOB leads to.
std::vector<uint8_t> blob_bytes(ApiCall &call, uint64_t blob);
// A DER value: its tag, its length and its content.
std::vector<uint8_t> der_value(uint8_t tag, std::span<const uint8_t> content);
// The DER encoding of a dotted object identifier, empty for a text that is none.
std::vector<uint8_t> der_identifier(const std::string &text);
// CERT_PUBLIC_KEY_INFO in its encoded form, SubjectPublicKeyInfo; empty when its algorithm has no such name.
std::vector<uint8_t> encoded_public_key(ApiCall &call, uint64_t information);
// The PRIVATEKEYBLOB of an RSA key pair, for signing or for exchange; empty for another key.
std::vector<uint8_t> rsa_private_blob(EVP_PKEY *key, bool signing);
// Puts the private key that came with a certificate in a container of its own, where the program finds it by the certificate's provider
// information, and hands a provider that has it open; zero when the key is no RSA one.
uint64_t open_container(const ApiRegistry &registry, ApiCall &call, EVP_PKEY *key, const KeyProvider &named);
// Hands bytes to a caller that asks for the size with a null buffer.
void answer_sized(ApiCall &call, uint64_t buffer, uint64_t size, std::span<const uint8_t> bytes);

void register_certificates_api(ApiRegistry &registry, KernelContext &context);
void register_pfx_api(ApiRegistry &registry, KernelContext &context);
void register_certificate_codec_api(ApiRegistry &registry, KernelContext &context);
void register_revocation_api(ApiRegistry &registry, KernelContext &context);
void register_certificate_files_api(ApiRegistry &registry, KernelContext &context);
void register_system_stores_api(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive);
void register_certificate_names_api(ApiRegistry &registry, KernelContext &context);

}
