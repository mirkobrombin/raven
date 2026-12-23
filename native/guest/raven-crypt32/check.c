/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "message.h"

/* What a digest of the content covers: a structure without its own tag and length, anything else whole. */
struct span digested_content(const struct message *message)
{
	struct span all = {message->content.data, message->content.size};
	struct element structure;

	if (message->structured && der_next(&all, &structure))
		return structure.content;
	return all;
}

/* An issuer as it is encoded and a serial number with its last byte first, against those of a message. */
BOOL same_certificate(const CERT_INFO *info, struct span issuer, struct span serial)
{
	DWORD size = info->SerialNumber.cbData, at;

	while (size && !info->SerialNumber.pbData[size - 1])
		--size;
	while (serial.size && !*serial.data) {
		++serial.data;
		--serial.size;
	}
	if (size != serial.size || info->Issuer.cbData != issuer.size || memcmp(info->Issuer.pbData, issuer.data, issuer.size))
		return FALSE;
	for (at = 0; at < size; ++at)
		if (info->SerialNumber.pbData[at] != serial.data[size - 1 - at])
			return FALSE;
	return TRUE;
}

BOOL signer_digest(struct message *message, const struct signer_parts *signer, BYTE *digest, DWORD *size)
{
	const struct span content = digested_content(message);
	struct span parameters;
	char oid[LONGEST_OID];

	if (!read_algorithm(signer->hash_algorithm, oid, sizeof oid, &parameters))
		return FALSE;
	*size = hash_bytes(hash_name(oid), &content, 1, digest);
	return *size != 0;
}

/* The value of the signed attribute that holds the content's digest. */
static BOOL signed_digest(struct span attributes, struct span *digest)
{
	struct element all, attribute, name, values;
	char oid[LONGEST_OID];

	if (!der_expect(&attributes, 0xa0, &all))
		return FALSE;
	while (der_optional(&all.content, DER_SEQUENCE, &attribute))
		if (der_expect(&attribute.content, DER_OID, &name) && der_oid_text(name.content, oid, sizeof oid) &&
			!lstrcmpA(oid, szOID_RSA_messageDigest) && der_expect(&attribute.content, DER_SET, &values) &&
			der_expect(&values.content, DER_OCTETS, &name)) {
			*digest = name.content;
			return TRUE;
		}
	return FALSE;
}

/* Checks a signer's signature with a public key. It covers the content's digest or, when there are signed attributes, those, one of which
 * is the content's digest; they are digested as the set they stand for and not with the tag they have in the message. */
BOOL verify_signer(struct message *message, DWORD index, const CERT_PUBLIC_KEY_INFO *key)
{
	static const BYTE set_tag = DER_SET;
	struct signer_parts signer;
	CRYPT_ALGORITHM_IDENTIFIER algorithm;
	struct span parameters, stored, parts[2];
	BYTE digest[LARGEST_HASH];
	DWORD size;
	char hash[LONGEST_OID], signature[LONGEST_OID];

	if (index >= message->signers.count) {
		SetLastError((DWORD)CRYPT_E_INVALID_INDEX);
		return FALSE;
	}
	if (!read_signer((struct span){message->signers.at[index].data, message->signers.at[index].size}, &signer) ||
		!read_algorithm(signer.hash_algorithm, hash, sizeof hash, &parameters) ||
		!read_algorithm(signer.signature_algorithm, signature, sizeof signature, &parameters) || !signer_digest(message, &signer, digest, &size))
		return FALSE;
	if (signer.attributes.size) {
		if (!signed_digest(signer.attributes, &stored)) {
			SetLastError((DWORD)CRYPT_E_AUTH_ATTR_MISSING);
			return FALSE;
		}
		if (stored.size != size || memcmp(stored.data, digest, size)) {
			SetLastError((DWORD)CRYPT_E_HASH_VALUE);
			return FALSE;
		}
		parts[0] = (struct span){&set_tag, 1};
		parts[1] = (struct span){signer.attributes.data + 1, signer.attributes.size - 1};
		size = hash_bytes(hash_name(hash), parts, 2, digest);
	}
	algorithm.pszObjId = signature;
	algorithm.Parameters.cbData = parameters.size;
	algorithm.Parameters.pbData = (BYTE *)parameters.data;
	return size && verify_hash(key, &algorithm, hash_name(hash), digest, size, signer.signature);
}
