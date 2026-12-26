/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Values into bytes. Lengths are always written out, in the fewest bytes, under each of the three rules. */
#include "msasn1.h"

typedef struct {
	ASN1encoding_t target, current;
	ASN1octetstring_t *elements;
	ASN1uint32_t count, room;
	BOOL sorted;
} block;

int ASN1 ASN1BEREncCheck(ASN1encoding_t encoding, ASN1uint32_t count)
{
	const ASN1uint32_t used = encoding->buf ? (ASN1uint32_t)(encoding->pos - encoding->buf) : 0;
	if (encoding->buf && count <= encoding->size - used)
		return TRUE;
	if (encoding->dwFlags & ASN1ENCODE_SETBUFFER)
		return refuse_encoding(encoding, ASN1_ERR_OVERFLOW);
	const ASN1uint32_t size = encoding->buf ? encoding->size + max(count, encoding->size) : max(count, max(encoding->size, FIRST_ROOM));
	if (size < encoding->size)
		return refuse_encoding(encoding, ASN1_ERR_LARGE);
	ASN1octet_t *const bytes = encoding->buf ? LocalReAlloc(encoding->buf, size, LMEM_MOVEABLE) : take_memory(size);
	if (!bytes)
		return refuse_encoding(encoding, ASN1_ERR_MEMORY);
	encoding->buf = bytes;
	encoding->pos = bytes + used;
	encoding->size = size;
	return TRUE;
}

int ASN1 ASN1BEREncFlush(ASN1encoding_t encoding)
{
	/* An encoder that has its room and wrote nothing into it leaves one zero. */
	if (!encoding->buf) {
		if (!ASN1BEREncCheck(encoding, 1))
			return FALSE;
	} else if (encoding->pos == encoding->buf)
		*encoding->pos++ = 0;
	encoding->len = (ASN1uint32_t)(encoding->pos - encoding->buf);
	return TRUE;
}

BOOL put_bytes(ASN1encoding_t encoding, const void *bytes, ASN1uint32_t count)
{
	if (!ASN1BEREncCheck(encoding, count))
		return FALSE;
	CopyMemory(encoding->pos, bytes, count);
	encoding->pos += count;
	return TRUE;
}

/* Seven bits a byte, the highest first; every byte but the last has its top bit set. */
static ASN1uint32_t in_sevens(ASN1octet_t *bytes, ULONGLONG value)
{
	ASN1uint32_t count = 1;
	for (ULONGLONG rest = value >> 7; rest; rest >>= 7)
		++count;
	for (ASN1uint32_t index = count; index--; value >>= 7)
		bytes[index] = (ASN1octet_t)((value & 0x7f) | (index + 1 < count ? 0x80 : 0));
	return count;
}

int ASN1 ASN1BEREncTag(ASN1encoding_t encoding, ASN1uint32_t tag)
{
	ASN1octet_t bytes[6];
	ASN1uint32_t count = 1;
	const ASN1uint32_t number = tag & 0x1fffffff;
	bytes[0] = (ASN1octet_t)(tag >> 24 & 0xe0);
	if (number < LONG_TAG)
		bytes[0] |= number;
	else {
		bytes[0] |= LONG_TAG;
		count += in_sevens(bytes + 1, number);
	}
	return put_bytes(encoding, bytes, count);
}

static ASN1uint32_t length_bytes(ASN1octet_t *bytes, ASN1uint32_t length)
{
	if (length < 0x80) {
		bytes[0] = (ASN1octet_t)length;
		return 1;
	}
	const ASN1uint32_t count = ASN1uint32_uoctets(length);
	bytes[0] = (ASN1octet_t)(0x80 | count);
	for (ASN1uint32_t index = count; index; --index, length >>= 8)
		bytes[index] = (ASN1octet_t)length;
	return count + 1;
}
