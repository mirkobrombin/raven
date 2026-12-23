/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "crypt_private.h"

#define DEEPEST 32

void *crypt_allocate(SIZE_T size)
{
	return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);
}

void crypt_free(void *block)
{
	if (block)
		HeapFree(GetProcessHeap(), 0, block);
}

/* Takes the next element. The form without a length, which programs that write a message in pieces use, ends with two zero bytes that
 * belong to the element and not to its content. */
static BOOL next_element(struct span *from, struct element *out, int depth)
{
	const BYTE *start = from->data;
	DWORD left = from->size, length, count;
	struct span inside;
	struct element inner;

	if (left < 2 || depth > DEEPEST || (start[0] & 0x1f) == 0x1f)
		return FALSE;
	out->tag = start[0];
	length = start[1];
	start += 2;
	left -= 2;
	if (length == 0x80) {
		if (!(out->tag & 0x20))
			return FALSE;
		inside.data = start;
		inside.size = left;
		while (inside.size >= 2 && (inside.data[0] || inside.data[1]))
			if (!next_element(&inside, &inner, depth + 1))
				return FALSE;
		if (inside.size < 2)
			return FALSE;
		length = (DWORD)(inside.data - start);
		out->content.data = start;
		out->content.size = length;
		length += 2;
	} else {
		if (length & 0x80) {
			count = length & 0x7f;
			if (count > 4 || count > left)
				return FALSE;
			for (length = 0; count; --count, --left)
				length = length << 8 | *start++;
		}
		if (length > left)
			return FALSE;
		out->content.data = start;
		out->content.size = length;
	}
	out->whole.data = from->data;
	out->whole.size = (DWORD)(start - from->data) + length;
	from->data += out->whole.size;
	from->size -= out->whole.size;
	return TRUE;
}

BOOL der_next(struct span *from, struct element *out)
{
	return next_element(from, out, 0);
}

BOOL der_optional(struct span *from, BYTE tag, struct element *out)
{
	return from->size && from->data[0] == tag && der_next(from, out);
}

BOOL der_expect(struct span *from, BYTE tag, struct element *out)
{
	if (der_optional(from, tag, out))
		return TRUE;
	SetLastError(CRYPT_E_ASN1_BADTAG);
	return FALSE;
}
