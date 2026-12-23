/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "message.h"

/* A signer as the program described it, encoded already but for what depends on the content. */
struct pending_signer {
	struct buffer identity, hash_algorithm, signature_algorithm, attributes, other_attributes;
	struct private_key key;
	BOOL by_key, with_attributes;
};

/* A recipient's identity and public key, for which the content's key is encrypted. */
struct pending_recipient {
	struct buffer identity, key_algorithm;
	BCRYPT_KEY_HANDLE key;
	BOOL by_key;
};

struct writer {
	struct pending_signer *signers;
	struct pending_recipient *recipients;
	DWORD signer_count, recipient_count;
	BOOL release;
};

static BOOL refuse(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

/* A number that comes with its last byte first. */
void der_put_integer(struct buffer *to, const CRYPT_INTEGER_BLOB *number)
{
	const DWORD start = der_open(to, DER_INTEGER);
	DWORD at;

	for (at = number->cbData; at; --at)
		buffer_put(to, number->pbData + at - 1, 1);
	der_close(to, start);
}

void der_put_attributes(struct buffer *to, const CRYPT_ATTRIBUTE *attributes, DWORD count)
{
	DWORD at, value, start, values, sorted;

	for (at = 0; at < count; ++at) {
		start = der_open(to, DER_SEQUENCE);
		der_put_oid(to, attributes[at].pszObjId);
		values = der_open(to, DER_SET);
		sorted = to->size;
		for (value = 0; value < attributes[at].cValue; ++value)
			buffer_put(to, attributes[at].rgValue[value].pbData, attributes[at].rgValue[value].cbData);
		der_sort_set(to, sorted);
		der_close(to, values);
		der_close(to, start);
	}
}

/* The identity of a certificate, by its issuer and serial number or by its key's identifier; whether it is the latter. */
static BOOL put_identity(struct buffer *to, const CERT_INFO *info, const CERT_ID *id)
{
	const CERT_NAME_BLOB *issuer = &info->Issuer;
	const CRYPT_INTEGER_BLOB *serial = &info->SerialNumber;
	DWORD start;

	if (id && id->dwIdChoice == CERT_ID_KEY_IDENTIFIER) {
		der_put(to, 0x80, id->KeyId.pbData, id->KeyId.cbData);
		return TRUE;
	}
	if (id && id->dwIdChoice == CERT_ID_ISSUER_SERIAL_NUMBER) {
		issuer = &id->IssuerSerialNumber.Issuer;
		serial = &id->IssuerSerialNumber.SerialNumber;
	}
	start = der_open(to, DER_SEQUENCE);
	buffer_put(to, issuer->pbData, issuer->cbData);
	der_put_integer(to, serial);
	der_close(to, start);
	return FALSE;
}
