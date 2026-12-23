/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "message.h"

/* Lays a structure out in the caller's memory with what it points to behind it. The first pass has no memory and only counts. */
struct packer {
	BYTE *base;
	DWORD at;
};

typedef BOOL (*pack_function)(struct packer *to, const void *from);

BOOL give_bytes(void *out, DWORD *size, const void *data, DWORD count)
{
	const DWORD room = *size;

	*size = count;
	if (!out)
		return TRUE;
	if (room < count) {
		SetLastError(ERROR_MORE_DATA);
		return FALSE;
	}
	if (count)
		CopyMemory(out, data, count);
	return TRUE;
}

static BOOL give_number(void *out, DWORD *size, DWORD value)
{
	return give_bytes(out, size, &value, sizeof value);
}

static BOOL give_packed(void *out, DWORD *size, pack_function pack, const void *from)
{
	struct packer to = {NULL, 0};
	const DWORD room = *size;

	if (!pack(&to, from))
		return FALSE;
	*size = to.at;
	if (!out)
		return TRUE;
	if (room < to.at) {
		SetLastError(ERROR_MORE_DATA);
		return FALSE;
	}
	ZeroMemory(out, to.at);
	to.base = out;
	to.at = 0;
	return pack(&to, from);
}

static void *reserve(struct packer *to, DWORD size)
{
	void *place;

	to->at = (to->at + sizeof(void *) - 1) & ~(DWORD)(sizeof(void *) - 1);
	place = to->base ? to->base + to->at : NULL;
	to->at += size;
	return place;
}

static void pack_blob(struct packer *to, CRYPT_DATA_BLOB *out, struct span from)
{
	BYTE *bytes = reserve(to, from.size);

	if (!bytes)
		return;
	out->cbData = from.size;
	out->pbData = from.size ? bytes : NULL;
	if (from.size)
		CopyMemory(bytes, from.data, from.size);
}

/* An integer in the byte order the structures use, the last byte first. */
static void pack_integer(struct packer *to, CRYPT_INTEGER_BLOB *out, struct span from)
{
	BYTE *bytes = reserve(to, from.size);
	DWORD at;

	if (!bytes)
		return;
	out->cbData = from.size;
	out->pbData = bytes;
	for (at = 0; at < from.size; ++at)
		bytes[at] = from.data[from.size - 1 - at];
}

static BOOL pack_text(struct packer *to, LPSTR *out, struct span oid)
{
	char text[LONGEST_OID];
	char *place;

	if (!der_oid_text(oid, text, sizeof text))
		return FALSE;
	place = reserve(to, lstrlenA(text) + 1);
	if (place) {
		CopyMemory(place, text, lstrlenA(text) + 1);
		*out = place;
	}
	return TRUE;
}

static BOOL pack_algorithm(struct packer *to, CRYPT_ALGORITHM_IDENTIFIER *out, struct span encoded)
{
	CRYPT_ALGORITHM_IDENTIFIER ignored;
	struct element all, name;

	if (!to->base)
		out = &ignored;
	if (!der_expect(&encoded, DER_SEQUENCE, &all) || !der_expect(&all.content, DER_OID, &name) || !pack_text(to, &out->pszObjId, name.content))
		return FALSE;
	pack_blob(to, (CRYPT_DATA_BLOB *)&out->Parameters, all.content);
	return TRUE;
}

static DWORD count_elements(struct span from)
{
	struct element ignored;
	DWORD count = 0;

	while (from.size && der_next(&from, &ignored))
		++count;
	return count;
}

/* Attribute ::= SEQUENCE { type OBJECT IDENTIFIER, values SET }, any number of them inside the element. */
static BOOL pack_attributes(struct packer *to, CRYPT_ATTRIBUTES *out, struct span encoded)
{
	struct element all, attribute, part;
	CRYPT_ATTRIBUTE *list, ignored;
	CRYPT_ATTR_BLOB *values, unused;
	DWORD count, at, index;

	if (!encoded.size)
		return TRUE;
	if (!der_next(&encoded, &all))
		return FALSE;
	count = count_elements(all.content);
	list = reserve(to, count * sizeof *list);
	if (list) {
		out->cAttr = count;
		out->rgAttr = list;
	}
	for (at = 0; at < count; ++at) {
		CRYPT_ATTRIBUTE *place = list ? &list[at] : &ignored;
		if (!der_expect(&all.content, DER_SEQUENCE, &attribute) || !der_expect(&attribute.content, DER_OID, &part) ||
			!pack_text(to, &place->pszObjId, part.content) || !der_expect(&attribute.content, DER_SET, &part))
			return FALSE;
		place->cValue = count_elements(part.content);
		values = reserve(to, place->cValue * sizeof *values);
		place->rgValue = values;
		for (index = 0; index < place->cValue; ++index) {
			if (!der_next(&part.content, &attribute))
				return FALSE;
			pack_blob(to, values ? &values[index] : &unused, attribute.whole);
		}
	}
	return TRUE;
}

/* A signer or recipient known by its key and not by its certificate has a name of one part that holds the key's identifier. */
static void key_id_name(struct span key_id, struct buffer *name)
{
	const DWORD whole = der_open(name, DER_SEQUENCE), set = der_open(name, DER_SET), part = der_open(name, DER_SEQUENCE);

	der_put_oid(name, szOID_KEYID_RDN);
	der_put(name, DER_OCTETS, key_id.data, key_id.size);
	der_close(name, part);
	der_close(name, set);
	der_close(name, whole);
}

static BOOL pack_issuer(struct packer *to, CERT_NAME_BLOB *issuer, CRYPT_INTEGER_BLOB *serial, struct span issuer_from, struct span serial_from, struct span key_id)
{
	static const BYTE zero;
	struct buffer name = {0};
	const BOOL by_key = !issuer_from.size;
	BOOL done;

	if (by_key) {
		key_id_name(key_id, &name);
		issuer_from = (struct span){name.data, name.size};
		serial_from = (struct span){&zero, 1};
	}
	pack_blob(to, (CRYPT_DATA_BLOB *)issuer, issuer_from);
	pack_integer(to, serial, serial_from);
	done = !name.failed;
	buffer_free(&name);
	return done;
}

static void pack_identity(struct packer *to, CERT_ID *out, struct span issuer, struct span serial, struct span key_id)
{
	if (key_id.size) {
		if (to->base)
			out->dwIdChoice = CERT_ID_KEY_IDENTIFIER;
		pack_blob(to, (CRYPT_DATA_BLOB *)&out->KeyId, key_id);
		return;
	}
	if (to->base)
		out->dwIdChoice = CERT_ID_ISSUER_SERIAL_NUMBER;
	pack_blob(to, (CRYPT_DATA_BLOB *)&out->IssuerSerialNumber.Issuer, issuer);
	pack_integer(to, &out->IssuerSerialNumber.SerialNumber, serial);
}

static BOOL pack_signer(struct packer *to, const void *from)
{
	const struct signer_parts *signer = from;
	CMSG_SIGNER_INFO unused, *out = reserve(to, sizeof *out);

	if (!out)
		out = &unused;
	out->dwVersion = signer->version;
	if (!pack_issuer(to, &out->Issuer, &out->SerialNumber, signer->issuer, signer->serial, signer->key_id) ||
		!pack_algorithm(to, &out->HashAlgorithm, signer->hash_algorithm) ||
		!pack_algorithm(to, &out->HashEncryptionAlgorithm, signer->signature_algorithm))
		return FALSE;
	pack_blob(to, &out->EncryptedHash, signer->signature);
	return pack_attributes(to, &out->AuthAttrs, signer->attributes) && pack_attributes(to, &out->UnauthAttrs, signer->other_attributes);
}

static BOOL pack_cms_signer(struct packer *to, const void *from)
{
	const struct signer_parts *signer = from;
	CMSG_CMS_SIGNER_INFO unused, *out = reserve(to, sizeof *out);

	if (!out)
		out = &unused;
	out->dwVersion = signer->version;
	pack_identity(to, &out->SignerId, signer->issuer, signer->serial, signer->key_id);
	if (!pack_algorithm(to, &out->HashAlgorithm, signer->hash_algorithm) ||
		!pack_algorithm(to, &out->HashEncryptionAlgorithm, signer->signature_algorithm))
		return FALSE;
	pack_blob(to, &out->EncryptedHash, signer->signature);
	return pack_attributes(to, &out->AuthAttrs, signer->attributes) && pack_attributes(to, &out->UnauthAttrs, signer->other_attributes);
}

static BOOL pack_signer_certificate(struct packer *to, const void *from)
{
	const struct signer_parts *signer = from;
	CERT_INFO unused, *out = reserve(to, sizeof *out);

	if (!out)
		out = &unused;
	return pack_issuer(to, &out->Issuer, &out->SerialNumber, signer->issuer, signer->serial, signer->key_id);
}

static BOOL pack_signer_id(struct packer *to, const void *from)
{
	const struct signer_parts *signer = from;
	CERT_ID unused, *out = reserve(to, sizeof *out);

	pack_identity(to, out ? out : &unused, signer->issuer, signer->serial, signer->key_id);
	return TRUE;
}

static BOOL pack_recipient(struct packer *to, const void *from)
{
	const struct recipient_parts *recipient = from;
	CERT_INFO unused, *out = reserve(to, sizeof *out);

	if (!out)
		out = &unused;
	return pack_issuer(to, &out->Issuer, &out->SerialNumber, recipient->issuer, recipient->serial, recipient->key_id) &&
		pack_algorithm(to, &out->SignatureAlgorithm, recipient->algorithm);
}
