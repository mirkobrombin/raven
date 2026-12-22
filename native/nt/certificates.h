#pragma once

// What the certificate functions of crypt32 share: the stores, the properties of certificates and the layout of Windows' structures.

#include "kernel_context.h"

#include <openssl/evp.h>
#include <openssl/x509.h>

#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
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

// A certificate store: the encoded certificates it holds, in the order they were added, and for a collection the stores it gathers.
class CertificateStore : public KernelObject {
public:
	std::vector<std::vector<uint8_t>> certificates;
	std::vector<std::shared_ptr<CertificateStore>> members;

	// Its own certificates and then those of its members.
	std::vector<std::vector<uint8_t>> all() const
	{
		auto found = certificates;
		for (const auto &member : members)
			for (auto &certificate : member->all())
				found.push_back(std::move(certificate));
		return found;
	}
	bool remove(const std::vector<uint8_t> &certificate)
	{
		if (const auto at = std::find(certificates.begin(), certificates.end(), certificate); at != certificates.end()) {
			certificates.erase(at);
			return true;
		}
		return std::any_of(members.begin(), members.end(), [&](const auto &member) { return member->remove(certificate); });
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
// Hands bytes to a caller that asks for the size with a null buffer.
void answer_sized(ApiCall &call, uint64_t buffer, uint64_t size, std::span<const uint8_t> bytes);

void register_certificates_api(ApiRegistry &registry, KernelContext &context);
void register_certificate_codec_api(ApiRegistry &registry, KernelContext &context);
void register_certificate_names_api(ApiRegistry &registry, KernelContext &context);

}
