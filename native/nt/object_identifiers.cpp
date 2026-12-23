#include "object_identifiers.h"

#include <algorithm>

namespace raven {

namespace {

// The algorithms only CNG has, and those whose parameters name them.
constexpr uint32_t cng_only = 0xffffffff, by_parameters = 0xfffffffe, rsa_signature = 0x2400;
constexpr std::u16string_view curve = u"CryptOIDInfoECCParameters";

constexpr ObjectIdentifier entries[] = {
	{"1.2.840.113549.2.5", u"md5", 1, 0x8003, 0, u"MD5", u""},
	{"1.3.14.3.2.26", u"sha1", 1, 0x8004, 0, u"SHA1", u""},
	{"2.16.840.1.101.3.4.2.1", u"sha256", 1, 0x800c, 0, u"SHA256", u""},
	{"2.16.840.1.101.3.4.2.2", u"sha384", 1, 0x800d, 0, u"SHA384", u""},
	{"2.16.840.1.101.3.4.2.3", u"sha512", 1, 0x800e, 0, u"SHA512", u""},
	{"1.3.14.3.2.7", u"des", 2, 0x6601, 0, u"DES", u""},
	{"1.2.840.113549.3.7", u"3des", 2, 0x6603, 0, u"3DES", u""},
	{"1.2.840.113549.3.2", u"rc2", 2, 0x6602, 0, u"RC2", u""},
	{"1.2.840.113549.3.4", u"rc4", 2, 0x6801, 0, u"RC4", u""},
	{"2.16.840.1.101.3.4.1.2", u"aes128", 2, 0x660e, 128, u"AES", u""},
	{"2.16.840.1.101.3.4.1.22", u"aes192", 2, 0x660f, 192, u"AES", u""},
	{"2.16.840.1.101.3.4.1.42", u"aes256", 2, 0x6610, 256, u"AES", u""},
	{"1.2.840.113549.1.1.1", u"RSA", 3, 0xa400, 0, u"RSA", u""},
	{"1.2.840.10040.4.1", u"DSA", 3, 0x2200, 0, u"DSA", u""},
	{"1.2.840.10045.2.1", u"ECC", 3, by_parameters, 0, curve, curve},
	{"1.2.840.113549.1.1.4", u"md5RSA", 4, 0x8003, rsa_signature, u"MD5", u"RSA"},
	{"1.2.840.113549.1.1.5", u"sha1RSA", 4, 0x8004, rsa_signature, u"SHA1", u"RSA"},
	{"1.2.840.113549.1.1.11", u"sha256RSA", 4, 0x800c, rsa_signature, u"SHA256", u"RSA"},
	{"1.2.840.113549.1.1.12", u"sha384RSA", 4, 0x800d, rsa_signature, u"SHA384", u"RSA"},
	{"1.2.840.113549.1.1.13", u"sha512RSA", 4, 0x800e, rsa_signature, u"SHA512", u"RSA"},
	{"1.2.840.10045.4.1", u"sha1ECDSA", 4, cng_only, 0, u"SHA1", curve},
	{"1.2.840.10045.4.3.2", u"sha256ECDSA", 4, cng_only, 0, u"SHA256", curve},
	{"1.2.840.10045.4.3.3", u"sha384ECDSA", 4, cng_only, 0, u"SHA384", curve},
	{"1.2.840.10045.4.3.4", u"sha512ECDSA", 4, cng_only, 0, u"SHA512", curve},
	{"2.5.4.3", u"CN", 5, 0, 0, u"", u""},
	{"2.5.4.7", u"L", 5, 0, 0, u"", u""},
	{"2.5.4.10", u"O", 5, 0, 0, u"", u""},
	{"2.5.4.11", u"OU", 5, 0, 0, u"", u""},
	{"1.2.840.113549.1.9.1", u"E", 5, 0, 0, u"", u""},
	{"2.5.4.6", u"C", 5, 0, 0, u"", u""},
	{"2.5.4.8", u"S", 5, 0, 0, u"", u""},
	{"2.5.4.9", u"STREET", 5, 0, 0, u"", u""},
	{"2.5.4.12", u"T", 5, 0, 0, u"", u""},
	{"2.5.4.42", u"G", 5, 0, 0, u"", u""},
	{"2.5.4.43", u"I", 5, 0, 0, u"", u""},
	{"2.5.4.4", u"SN", 5, 0, 0, u"", u""},
	{"0.9.2342.19200300.100.1.25", u"DC", 5, 0, 0, u"", u""},
	{"2.5.4.5", u"SERIALNUMBER", 5, 0, 0, u"", u""},
	{"2.5.4.13", u"Description", 5, 0, 0, u"", u""},
	{"2.5.4.17", u"PostalCode", 5, 0, 0, u"", u""},
	{"2.5.29.14", u"Subject Key Identifier", 6, 0, 0, u"", u""},
	{"2.5.29.15", u"Key Usage", 6, 0, 0, u"", u""},
	{"2.5.29.17", u"Subject Alternative Name", 6, 0, 0, u"", u""},
	{"2.5.29.18", u"Issuer Alternative Name", 6, 0, 0, u"", u""},
	{"2.5.29.19", u"Basic Constraints", 6, 0, 0, u"", u""},
	{"2.5.29.31", u"CRL Distribution Points", 6, 0, 0, u"", u""},
	{"2.5.29.32", u"Certificate Policies", 6, 0, 0, u"", u""},
	{"2.5.29.35", u"Authority Key Identifier", 6, 0, 0, u"", u""},
	{"2.5.29.37", u"Enhanced Key Usage", 6, 0, 0, u"", u""},
	{"1.3.6.1.5.5.7.1.1", u"Authority Information Access", 6, 0, 0, u"", u""},
	{"1.3.6.1.5.5.7.3.1", u"Server Authentication", 7, 0, 0, u"", u""},
	{"1.3.6.1.5.5.7.3.2", u"Client Authentication", 7, 0, 0, u"", u""},
	{"1.3.6.1.5.5.7.3.3", u"Code Signing", 7, 0, 0, u"", u""},
	{"1.3.6.1.5.5.7.3.4", u"Secure Email", 7, 0, 0, u"", u""},
	{"1.3.6.1.5.5.7.3.8", u"Time Stamping", 7, 0, 0, u"", u""},
	{"1.3.6.1.5.5.7.3.9", u"OCSP Signing", 7, 0, 0, u"", u""},
	{"1.3.6.1.4.1.311.10.3.4", u"Encrypting File System", 7, 0, 0, u"", u""},
	{"1.3.6.1.4.1.311.10.3.12", u"Document Signing", 7, 0, 0, u"", u""},
	{"1.3.6.1.4.1.311.20.2.2", u"Smart Card Logon", 7, 0, 0, u"", u""},
};

}

std::span<const ObjectIdentifier> object_identifiers() { return entries; }

const ObjectIdentifier *find_identifier(std::string_view oid, uint32_t group)
{
	const auto found = std::find_if(std::begin(entries), std::end(entries), [&](const auto &entry) { return entry.oid == oid && (!group || entry.group == group); });
	return found == std::end(entries) ? nullptr : found;
}

}
