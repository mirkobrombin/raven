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

// The encoded bytes of a certificate, a revocation list or a trust list together with what programs gave it: its properties by number, and the private
// key that came with it. A copy is the same element and shares them, as a store and the contexts of what it holds do; the bytes alone,
// read again from somewhere, make an element of their own without any.
class Encoding : public std::vector<uint8_t> {
public:
	Encoding() = default;
	Encoding(std::vector<uint8_t> bytes) : std::vector<uint8_t>(std::move(bytes)) {}

	std::vector<uint8_t> property(uint32_t number) const;
	// The one given last comes first.
	using Properties = std::vector<std::pair<uint32_t, std::vector<uint8_t>>>;
	Properties properties() const;
	// An empty value takes the property away.
	void give(uint32_t number, std::vector<uint8_t> value) const;
	std::shared_ptr<EVP_PKEY> key() const;
	void give_key(std::shared_ptr<EVP_PKEY> key) const;
	// Takes what another element was given; what both have stays as it is here unless the other goes first.
	void inherit(const Encoding &other, bool other_first) const;
	// The same bytes as an element of its own, with a copy of what this one was given.
	Encoding apart() const;
	bool is(const Encoding &other) const { return given == other.given; }

private:
	struct Given {
		std::mutex lock;
		Properties properties;
		std::shared_ptr<EVP_PKEY> key;
	};
	std::shared_ptr<Given> given = std::make_shared<Given>();
};

// Where an element is among those of a store: itself, or else one with the same bytes.
template<typename Elements>
auto find_element(Elements &elements, const Encoding &element)
{
	const auto itself = std::find_if(elements.begin(), elements.end(), [&](const Encoding &held) { return held.is(element); });
	return itself != elements.end() ? itself : std::find(elements.begin(), elements.end(), element);
}

// Puts an element among those of a store. What was added last is listed first, so a store that is written and read again, or copied one by
// one, is turned around.
inline void hold_element(std::vector<Encoding> &held, Encoding element) { held.insert(held.begin(), std::move(element)); }

// A certificate store: the encoded certificates, revocation lists and trust lists it holds, in the order they are listed, and for a
// collection the stores it gathers.
class CertificateStore : public KernelObject {
public:
	std::vector<Encoding> certificates, lists, trust_lists;
	// A store a collection gathers. Those of a higher priority are listed first.
	struct Member {
		std::shared_ptr<CertificateStore> store;
		bool takes_elements = false;
		uint32_t priority = 0;
	};
	std::vector<Member> members;
	bool is_collection = false;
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
	// Keeps what one of its elements, or of its members', was given.
	void element_changed(const Encoding &element) const
	{
		const auto itself = [&](const Encoding &held) { return held.is(element); };
		const auto among = [&](const std::vector<Encoding> &held) { return std::any_of(held.begin(), held.end(), itself); };
		if (!read_only && (among(certificates) || among(lists) || among(trust_lists)))
			changed();
		for (const auto &member : members)
			member.store->element_changed(element);
	}
	// Where an element that is added goes: a collection has none of its own, and gives it to the first member that takes them. None may.
	CertificateStore *receiving()
	{
		if (!is_collection)
			return this;
		const auto taking = std::find_if(members.begin(), members.end(), [](const Member &member) { return member.takes_elements; });
		return taking == members.end() ? nullptr : taking->store->receiving();
	}
	void gather_from(Member member)
	{
		const auto at = std::find_if(members.begin(), members.end(), [&](const Member &other) { return other.priority < member.priority; });
		members.insert(at, std::move(member));
	}
	// Its own certificates, or lists, and then those of its members.
	std::vector<Encoding> all() const { return gather(&CertificateStore::certificates); }
	std::vector<Encoding> all_lists() const { return gather(&CertificateStore::lists); }
	std::vector<Encoding> all_trust_lists() const { return gather(&CertificateStore::trust_lists); }
	bool remove(const Encoding &certificate) { return drop(&CertificateStore::certificates, certificate); }
	bool remove_list(const Encoding &list) { return drop(&CertificateStore::lists, list); }
	bool remove_trust_list(const Encoding &list) { return drop(&CertificateStore::trust_lists, list); }

private:
	std::vector<Encoding> gather(std::vector<Encoding> CertificateStore::*kind) const
	{
		auto found = this->*kind;
		for (const auto &member : members)
			for (auto &encoded : member.store->gather(kind))
				found.push_back(std::move(encoded));
		return found;
	}
	bool drop(std::vector<Encoding> CertificateStore::*kind, const Encoding &encoded)
	{
		auto &held = this->*kind;
		if (const auto at = find_element(held, encoded); at != held.end()) {
			held.erase(at);
			changed();
			return true;
		}
		return std::any_of(members.begin(), members.end(), [&](const auto &member) { return member.store->drop(kind, encoded); });
	}
};

// The element a context in the guest stands for, from when the context is made until it is released.
void name_context(uint64_t context, const Encoding &element);
void forget_context(uint64_t context);

// The contexts of lists that programs hold, each with its references: a duplicate is the same context.
class HeldContexts {
public:
	explicit HeldContexts(GuestAllocator &allocator) : allocator(allocator) {}
	// A block with what `image` lays out for an address; zero when there is no memory for it.
	uint64_t create(ApiCall &call, const Encoding &element, const std::function<std::vector<uint8_t>(uint64_t address)> &image);
	uint64_t share(uint64_t context);
	// Whether that was the last reference, with which the context goes once `last` has been told.
	bool release(uint64_t context, const std::function<void()> &last = {});

private:
	std::mutex lock;
	std::map<uint64_t, uint32_t> references;
	GuestAllocator &allocator;
};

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

// Numbers of a CRYPT_INTEGER_BLOB, least significant byte first, are the same when they differ in leading zeros alone.
bool same_number(std::vector<uint8_t> first, std::vector<uint8_t> second);
// CRYPT_KEY_PROV_INFO: the container and the provider of a certificate's private key, their type and flags, and which of its keys it is.
struct KeyProvider {
	std::u16string container, provider;
	uint32_t type = 1, flags = 0, use = 1;

	std::vector<uint8_t> packed() const;
	static std::optional<KeyProvider> unpacked(const std::vector<uint8_t> &bytes);
};

// E_ACCESSDENIED, for a collection without a member that takes elements.
constexpr uint32_t error_no_receiving_store = 0x80070005;
// The numbers of the elements in serialized stores.
constexpr uint32_t certificate_element = 32, list_element = 33, trust_element = 34;
// An element as serialized stores hold it: behind the properties it has, each with its number, its length and its bytes.
struct StoreElement {
	uint32_t kind;
	Encoding encoded;
};
std::vector<uint8_t> written_element(uint32_t kind, const Encoding &encoded);
// The elements up to the closing one; nothing for bytes that are cut short.
std::optional<std::vector<StoreElement>> read_elements(std::span<const uint8_t> bytes);

// An element of an encoding that begins with it: its tag, and where its content lies. The content of one that is cut short has no place.
struct DerElement {
	uint8_t tag = 0;
	size_t content = 0, length = 0;

	size_t size() const { return content + length; }
	explicit operator bool() const { return content != 0; }
};
DerElement first_element(std::span<const uint8_t> bytes);

// What an element of a store is.
enum class ElementKind { certificate, revocation_list, trust_list };

// CERT_*_PROP_ID, the properties that are worked out when nobody gave them.
constexpr uint32_t property_sha1 = 3, property_md5 = 4, property_access_state = 14, property_signature_hash = 15, property_key_identifier = 20, property_key_md5 = 25,
	property_issuer_serial_md5 = 28, property_subject_md5 = 29, property_signature_name = 89, property_key_bits = 92, property_sha256 = 107;
std::vector<uint8_t> worked_out_property(ElementKind kind, const Encoding &encoded, uint32_t number);
// CertGet*ContextProperty(context, property, buffer, size).
void answer_property(ApiCall &call, NativeObjects &objects, ElementKind kind);

// The trust list in a message, whose signers nobody has checked: where it lies in the bytes. Nothing for bytes that hold none.
std::optional<std::pair<size_t, size_t>> trust_list_in(std::span<const uint8_t> message);

// The same trust list laid out for a quick search, as its first extension asks: the entries lie in buckets, and the extension says where
// each begins. Nothing for a list without that extension.
std::optional<std::vector<uint8_t>> sorted_trust_list(std::span<const uint8_t> content);

// Whether a program added an authority to the root store and it has been taken away since.
bool withdrawn_root(const Encoding &certificate);

// Puts an encoding among those of a store the way CERT_STORE_ADD_* asks: `same` tells whether one of them is the same element, and `newer`
// whether the new one is later than it. The error, or zero with the element the store holds in `kept`.
uint32_t place_in_store(std::vector<Encoding> &held, const Encoding &encoded, uint32_t disposition, const std::function<bool(const Encoding &)> &same,
	const std::function<bool(const Encoding &)> &newer, Encoding &kept);
// The element a CERT_CONTEXT, a CRL_CONTEXT or a CTL_CONTEXT stands for.
Encoding certificate_encoding(ApiCall &call, uint64_t certificate);
// Where a walk through the elements of a store goes on after the context it gave last, which it takes back.
template<typename Contexts>
size_t after_previous(ApiCall &call, Contexts &contexts, const std::vector<Encoding> &elements, uint64_t previous)
{
	if (!previous)
		return 0;
	const auto at = find_element(elements, certificate_encoding(call, previous));
	contexts.release(previous);
	return size_t(at - elements.begin()) + (at != elements.end());
}
// Serves a call through another function of the registry.
uint64_t serve(const ApiRegistry &registry, ApiCall &call, std::string_view name, std::vector<uint64_t> arguments);
// A time of a certificate as a FILETIME, zero for none, and the present one.
uint64_t filetime_of(const ASN1_TIME *time);
uint64_t now_ticks();
// The certificate in an encoding, or null.
X509Pointer parse_certificate(std::span<const uint8_t> bytes);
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
void register_trust_lists_api(ApiRegistry &registry, KernelContext &context);
void register_certificate_files_api(ApiRegistry &registry, KernelContext &context);
void register_system_stores_api(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive);
void register_certificate_names_api(ApiRegistry &registry, KernelContext &context);

}
