#include "certificates.h"

#include <openssl/x509v3.h>

#include <cstring>

// The revocation lists of crypt32: their contexts, the stores that hold them, and the checks of certificates against them and against
// their issuers.

namespace raven {

namespace {

constexpr uint32_t error_access_denied = 5, error_invalid_handle = 6, error_invalid_argument = 0x80070057, error_not_found = 0x80092004, error_bad_tag = 0x8009310b,
	error_self_signed = 0x80092007, error_revoked = 0x80092010, error_no_check = 0x80092012, error_offline = 0x80092013;
// CERT_STORE_*_FLAG: what a certificate is checked for, and which lists are wanted.
constexpr uint32_t check_signature = 1, check_time = 2, check_revocation = 4, base_list = 0x100, delta_list = 0x200, no_list = 0x10000, no_issuer = 0x20000;

using ListPointer = std::unique_ptr<X509_CRL, decltype(&X509_CRL_free)>;

ListPointer parse_list(std::span<const uint8_t> bytes)
{
	const unsigned char *at = bytes.data();
	return ListPointer(d2i_X509_CRL(nullptr, &at, long(bytes.size())), X509_CRL_free);
}

std::vector<uint8_t> name_encoding(const X509_NAME *name) { return der_encoding(i2d_X509_NAME, const_cast<X509_NAME *>(name)); }

// A serial number as CRYPT_INTEGER_BLOB holds it: least significant byte first.
std::vector<uint8_t> serial_bytes(const ASN1_INTEGER *serial)
{
	auto bytes = asn1_bytes(serial);
	std::reverse(bytes.begin(), bytes.end());
	return bytes;
}

bool is_delta(const X509_CRL *list) { return X509_CRL_get_ext_by_NID(const_cast<X509_CRL *>(list), NID_delta_crl, -1) >= 0; }

bool signed_by(X509_CRL *list, X509 *issuer)
{
	const std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(issuer ? X509_get_pubkey(issuer) : nullptr, EVP_PKEY_free);
	return key && X509_CRL_verify(list, key.get()) == 1;
}

bool in_force(const X509_CRL *list)
{
	const auto now = now_ticks(), next = filetime_of(X509_CRL_get0_nextUpdate(list));
	return now >= filetime_of(X509_CRL_get0_lastUpdate(list)) && (!next || now <= next);
}

const X509_REVOKED *revoked_entry(X509_CRL *list, X509 *certificate)
{
	X509_REVOKED *entry = nullptr;
	return X509_CRL_get0_by_cert(list, &entry, certificate) == 1 ? entry : nullptr;
}
