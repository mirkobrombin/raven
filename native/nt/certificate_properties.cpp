// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#include "certificates.h"

#include <openssl/x509v3.h>

#include <cstring>

// The properties of certificates and lists that nobody gave them: hashes of the whole and of its parts, and what names its key and its
// signature. Each is worked out when it is first asked for, and is one of the element's properties from then on.

namespace raven {

namespace {

constexpr uint32_t error_invalid_argument = 0x80070057, error_not_found = 0x80092004, error_bad_tag = 0x8009310b;

using Bytes = std::vector<uint8_t>;

Bytes digest_of(const EVP_MD *kind, std::span<const uint8_t> bytes)
{
	Bytes digest(kind ? size_t(EVP_MD_get_size(kind)) : 0);
	if (kind)
		EVP_Digest(bytes.data(), bytes.size(), digest.data(), nullptr, kind, nullptr);
	return digest;
}

// What is signed in a certificate or a revocation list: the first element inside the whole.
std::span<const uint8_t> signed_part(std::span<const uint8_t> whole)
{
	const auto outer = first_element(whole);
	const auto inner = whole.subspan(outer.content, outer.length);
	return inner.first(first_element(inner).size());
}

// The two halves of the name of a signature's algorithm.
struct SignatureKind {
	int hash = NID_undef, key = NID_undef;

	explicit SignatureKind(int algorithm) { OBJ_find_sigid_algs(algorithm, &hash, &key); }
};

Bytes signature_hash(ElementKind kind, const Encoding &encoded)
{
	const unsigned char *at = encoded.data();
	int algorithm = NID_undef;
	if (kind == ElementKind::certificate) {
		if (const auto certificate = parse_certificate(encoded))
			algorithm = X509_get_signature_nid(certificate.get());
	} else if (const std::unique_ptr<X509_CRL, decltype(&X509_CRL_free)> list(d2i_X509_CRL(nullptr, &at, long(encoded.size())), X509_CRL_free); list) {
		algorithm = X509_CRL_get_signature_nid(list.get());
	}
	const SignatureKind signature(algorithm);
	return signature.hash == NID_undef ? Bytes() : digest_of(EVP_get_digestbynid(signature.hash), signed_part(encoded));
}

Bytes wide_text(std::string_view text)
{
	Bytes bytes((text.size() + 1) * 2);
	for (size_t index = 0; index < text.size(); ++index)
		bytes[index * 2] = uint8_t(text[index]);
	return bytes;
}

// The algorithms of a certificate's signature as CNG names them.
Bytes signature_name(X509 *certificate)
{
	const SignatureKind signature(X509_get_signature_nid(certificate));
	const char *const key = signature.key == NID_rsaEncryption ? "RSA" : signature.key == NID_X9_62_id_ecPublicKey ? "ECDSA" : signature.key == NID_dsa ? "DSA" : nullptr;
	const char *const hash = signature.hash == NID_undef ? nullptr : OBJ_nid2sn(signature.hash);
	return key && hash ? wide_text(std::string(key) + "/" + hash) : Bytes();
}
