/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "message.h"

BOOL items_add(struct items *items, const void *data, DWORD size)
{
	struct buffer *grown;

	if (items->count == items->room) {
		grown = crypt_allocate((items->room * 2 + 4) * sizeof *grown);
		if (!grown)
			return FALSE;
		if (items->count)
			CopyMemory(grown, items->at, items->count * sizeof *grown);
		crypt_free(items->at);
		items->at = grown;
		items->room = items->room * 2 + 4;
	}
	ZeroMemory(&items->at[items->count], sizeof *items->at);
	buffer_put(&items->at[items->count], data, size);
	if (items->at[items->count].failed)
		return FALSE;
	++items->count;
	return TRUE;
}

BOOL items_remove(struct items *items, DWORD index)
{
	if (index >= items->count) {
		SetLastError((DWORD)CRYPT_E_INVALID_INDEX);
		return FALSE;
	}
	buffer_free(&items->at[index]);
	MoveMemory(&items->at[index], &items->at[index + 1], (--items->count - index) * sizeof *items->at);
	return TRUE;
}

void items_free(struct items *items)
{
	while (items->count)
		items_remove(items, items->count - 1);
	crypt_free(items->at);
	ZeroMemory(items, sizeof *items);
}

/* AlgorithmIdentifier ::= SEQUENCE { algorithm OBJECT IDENTIFIER, parameters ANY OPTIONAL } */
BOOL read_algorithm(struct span encoded, char *oid, DWORD room, struct span *parameters)
{
	struct element all, name;

	if (!der_expect(&encoded, DER_SEQUENCE, &all) || !der_expect(&all.content, DER_OID, &name) || !der_oid_text(name.content, oid, room))
		return FALSE;
	*parameters = all.content;
	return TRUE;
}

static BOOL read_number(struct span *from, DWORD *value)
{
	struct element number;
	DWORD at;

	if (!der_expect(from, DER_INTEGER, &number) || number.content.size > 4)
		return FALSE;
	for (*value = at = 0; at < number.content.size; ++at)
		*value = *value << 8 | number.content.data[at];
	return TRUE;
}

/* Who signed or receives: IssuerAndSerialNumber ::= SEQUENCE { issuer Name, serialNumber INTEGER }, or [0] with the key's identifier. */
static BOOL read_identity(struct span *from, struct span *issuer, struct span *serial, struct span *key_id)
{
	struct element identity, part;

	if (der_optional(from, 0x80, &identity) || der_optional(from, 0xa0, &identity)) {
		*key_id = identity.content;
		return identity.tag == 0x80 || (der_expect(&identity.content, DER_OCTETS, &part) && (*key_id = part.content, TRUE));
	}
	if (!der_expect(from, DER_SEQUENCE, &identity) || !der_expect(&identity.content, DER_SEQUENCE, &part))
		return FALSE;
	*issuer = part.whole;
	if (!der_expect(&identity.content, DER_INTEGER, &part))
		return FALSE;
	*serial = part.content;
	return TRUE;
}

/* SignerInfo ::= SEQUENCE { version, identity, digestAlgorithm, [0] attributes OPTIONAL, signatureAlgorithm, signature OCTET STRING,
 * [1] attributes that are not signed OPTIONAL } */
BOOL read_signer(struct span encoded, struct signer_parts *out)
{
	struct element all, part;

	ZeroMemory(out, sizeof *out);
	if (!der_expect(&encoded, DER_SEQUENCE, &all) || !read_number(&all.content, &out->version) ||
		!read_identity(&all.content, &out->issuer, &out->serial, &out->key_id) || !der_expect(&all.content, DER_SEQUENCE, &part))
		return FALSE;
	out->hash_algorithm = part.whole;
	if (der_optional(&all.content, 0xa0, &part))
		out->attributes = part.whole;
	if (!der_expect(&all.content, DER_SEQUENCE, &part))
		return FALSE;
	out->signature_algorithm = part.whole;
	if (!der_expect(&all.content, DER_OCTETS, &part))
		return FALSE;
	out->signature = part.content;
	if (der_optional(&all.content, 0xa1, &part))
		out->other_attributes = part.whole;
	return TRUE;
}

/* KeyTransRecipientInfo ::= SEQUENCE { version, identity, keyEncryptionAlgorithm, encryptedKey OCTET STRING } */
BOOL read_recipient(struct span encoded, struct recipient_parts *out)
{
	struct element all, part;

	ZeroMemory(out, sizeof *out);
	if (!der_expect(&encoded, DER_SEQUENCE, &all) || !read_number(&all.content, &out->version) ||
		!read_identity(&all.content, &out->issuer, &out->serial, &out->key_id) || !der_expect(&all.content, DER_SEQUENCE, &part))
		return FALSE;
	out->algorithm = part.whole;
	if (!der_expect(&all.content, DER_OCTETS, &part))
		return FALSE;
	out->key = part.content;
	return TRUE;
}

/* ContentInfo ::= SEQUENCE { contentType OBJECT IDENTIFIER, [0] content OPTIONAL } inside a message. The content of plain data is an
 * octet string, and so is any in the newer syntax; the older one puts other structures in as they are. */
static BOOL read_content(struct message *message, struct span *from)
{
	struct element info, name, wrapped, content;

	if (!der_expect(from, DER_SEQUENCE, &info) || !der_expect(&info.content, DER_OID, &name) ||
		!der_oid_text(name.content, message->inner, sizeof message->inner))
		return FALSE;
	if (!der_optional(&info.content, 0xa0, &wrapped))
		return TRUE;
	if (!der_next(&wrapped.content, &content))
		return FALSE;
	message->content_given = TRUE;
	if ((content.tag & ~0x20) == DER_OCTETS)
		return der_octets(&content, &message->content);
	message->structured = TRUE;
	buffer_put(&message->content, content.whole.data, content.whole.size);
	return !message->content.failed;
}

static BOOL read_items(struct span from, struct items *to)
{
	struct element item;

	while (from.size)
		if (!der_next(&from, &item) || !items_add(to, item.whole.data, item.whole.size))
			return FALSE;
	return TRUE;
}

/* SignedData ::= SEQUENCE { version, digestAlgorithms SET, contentInfo, [0] certificates OPTIONAL, [1] crls OPTIONAL, signerInfos SET } */
static BOOL read_signed(struct message *message, struct span from)
{
	struct element part;
	struct signer_parts signer;
	DWORD at;

	if (!der_expect(&from, DER_SET, &part) || !read_content(message, &from))
		return FALSE;
	if (der_optional(&from, 0xa0, &part) && !read_items(part.content, &message->certificates))
		return FALSE;
	if (der_optional(&from, 0xa1, &part) && !read_items(part.content, &message->revocations))
		return FALSE;
	if (!der_expect(&from, DER_SET, &part) || !read_items(part.content, &message->signers))
		return FALSE;
	for (at = 0; at < message->signers.count; ++at)
		if (!read_signer((struct span){message->signers.at[at].data, message->signers.at[at].size}, &signer))
			return FALSE;
	return TRUE;
}
