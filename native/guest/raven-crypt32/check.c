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
