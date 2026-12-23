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
