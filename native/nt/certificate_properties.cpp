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

Bytes certificate_property(const Encoding &encoded, uint32_t number)
{
	const auto certificate = parse_certificate(encoded);
	if (!certificate)
		return {};
	const auto *const key = X509_get_X509_PUBKEY(certificate.get());
	const auto name_of = [](const X509_NAME *name) { return der_encoding(i2d_X509_NAME, const_cast<X509_NAME *>(name)); };
	switch (number) {
	case property_key_identifier: {
		if (const auto *own = X509_get0_subject_key_id(certificate.get()))
			return asn1_bytes(own);
		return digest_of(EVP_sha1(), der_encoding(i2d_X509_PUBKEY, key));
	}
	case property_key_md5: return digest_of(EVP_md5(), asn1_bytes(X509_get0_pubkey_bitstr(certificate.get())));
	case property_issuer_serial_md5: {
		// The number lies with its last byte first, as in the structures.
		auto bytes = name_of(X509_get_issuer_name(certificate.get()));
		const auto serial = asn1_bytes(X509_get0_serialNumber(certificate.get()));
		bytes.insert(bytes.end(), serial.rbegin(), serial.rend());
		return digest_of(EVP_md5(), bytes);
	}
	case property_subject_md5: return digest_of(EVP_md5(), name_of(X509_get_subject_name(certificate.get())));
	case property_signature_name: return signature_name(certificate.get());
	case property_key_bits: {
		const auto *const public_key = X509_get0_pubkey(certificate.get());
		const uint32_t bits = public_key ? uint32_t(EVP_PKEY_get_bits(public_key)) : 0;
		Bytes bytes(bits ? 4 : 0);
		if (bits)
			std::memcpy(bytes.data(), &bits, 4);
		return bytes;
	}
	default: return {};
	}
}

}

DerElement first_element(std::span<const uint8_t> bytes)
{
	if (bytes.size() < 2)
		return {};
	size_t length = bytes[1], at = 2;
	if (length & 0x80) {
		size_t count = length & 0x7f;
		if (!count || count > 4 || bytes.size() < at + count)
			return {};
		for (length = 0; count; --count)
			length = length << 8 | bytes[at++];
	}
	return length > bytes.size() - at ? DerElement() : DerElement{bytes[0], at, length};
}

Bytes worked_out_property(ElementKind kind, const Encoding &encoded, uint32_t number)
{
	switch (number) {
	case property_sha1: return digest_of(EVP_sha1(), encoded);
	case property_md5: return digest_of(EVP_md5(), encoded);
	case property_sha256: return digest_of(EVP_sha256(), encoded);
	case property_signature_hash: return kind == ElementKind::trust_list ? Bytes() : signature_hash(kind, encoded);
	default: return kind == ElementKind::certificate ? certificate_property(encoded, number) : Bytes();
	}
}

void answer_property(ApiCall &call, NativeObjects &objects, ElementKind kind)
{
	if (!call[0] || !call[3]) {
		call.fail(87);
		return;
	}
	const uint32_t number = call.u32(1);
	const auto encoded = certificate_encoding(call, call[0]);
	if (number == property_access_state) {
		// Whether a change of the element is kept: that of a system store is.
		const auto store = objects.object_as<CertificateStore>(call.load_pointer(call[0] + 4 * call.pointer_width()));
		answer_sized(call, call[2], call[3], Bytes{uint8_t(store && store->keep ? (store->read_only ? 2 : 3) : 0), 0, 0, 0});
		return;
	}
	auto value = encoded.property(number);
	if (value.empty() && !(value = worked_out_property(kind, encoded, number)).empty())
		encoded.give(number, value);
	if (!value.empty()) {
		answer_sized(call, call[2], call[3], value);
		return;
	}
	call.store<uint32_t>(call[3], 0);
	call.fail(kind == ElementKind::trust_list && number == property_signature_hash ? error_bad_tag :
		kind != ElementKind::certificate && number == property_key_identifier ? error_invalid_argument : error_not_found);
}

}
