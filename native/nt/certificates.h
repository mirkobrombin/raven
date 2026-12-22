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
