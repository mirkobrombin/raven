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

/* The length and the room for that many bytes behind it. */
int ASN1 ASN1BEREncLength(ASN1encoding_t encoding, ASN1uint32_t length)
{
	ASN1octet_t bytes[5];
	const ASN1uint32_t count = length_bytes(bytes, length);
	if (length > MAXDWORD - count)
		return refuse_encoding(encoding, ASN1_ERR_LARGE);
	return ASN1BEREncCheck(encoding, count + length) && put_bytes(encoding, bytes, count);
}

ASN1octet_t *put_value(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1uint32_t length)
{
	if (!ASN1BEREncTag(encoding, tag) || !ASN1BEREncLength(encoding, length))
		return NULL;
	ASN1octet_t *const room = encoding->pos;
	encoding->pos += length;
	return room;
}

static BOOL put_text(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1uint32_t length, const void *text)
{
	ASN1octet_t *const room = put_value(encoding, tag, length);
	if (room && length)
		CopyMemory(room, text, length);
	return room != NULL;
}

/* One byte is kept for the length; the end moves the content when that isn't enough. */
int ASN1 ASN1BEREncExplicitTag(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1uint32_t *place)
{
	if (!ASN1BEREncTag(encoding, tag | CONSTRUCTED << 24) || !ASN1BEREncCheck(encoding, 1))
		return FALSE;
	*place = (ASN1uint32_t)(encoding->pos - encoding->buf);
	*encoding->pos++ = 0;
	return TRUE;
}

int ASN1 ASN1BEREncEndOfContents(ASN1encoding_t encoding, ASN1uint32_t place)
{
	ASN1octet_t bytes[5];
	const ASN1uint32_t length = (ASN1uint32_t)(encoding->pos - encoding->buf) - place - 1, count = length_bytes(bytes, length);
	if (!ASN1BEREncCheck(encoding, count - 1))
		return FALSE;
	ASN1octet_t *const at = encoding->buf + place;
	if (count > 1)
		MoveMemory(at + count, at + 1, length);
	CopyMemory(at, bytes, count);
	encoding->pos += count - 1;
	return TRUE;
}

static BOOL put_integer(ASN1encoding_t encoding, ASN1uint32_t tag, const ASN1octet_t *bytes, ASN1uint32_t count)
{
	/* A first byte that only repeats the sign of the next is left out. */
	for (; count > 1 && ((!bytes[0] && !(bytes[1] & 0x80)) || (bytes[0] == 0xff && bytes[1] & 0x80)); ++bytes)
		--count;
	return put_text(encoding, tag, count, bytes);
}

int ASN1 ASN1BEREncSX(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1intx_t *value)
{
	return put_integer(encoding, tag, value->value, value->length);
}

int ASN1 ASN1BEREncS32(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1int32_t value)
{
	const ASN1octet_t bytes[] = {(ASN1octet_t)(value >> 24), (ASN1octet_t)(value >> 16), (ASN1octet_t)(value >> 8), (ASN1octet_t)value};
	return put_integer(encoding, tag, bytes, sizeof bytes);
}

int ASN1 ASN1BEREncU32(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1uint32_t value)
{
	const ASN1octet_t bytes[] = {0, (ASN1octet_t)(value >> 24), (ASN1octet_t)(value >> 16), (ASN1octet_t)(value >> 8), (ASN1octet_t)value};
	return put_integer(encoding, tag, bytes, sizeof bytes);
}

int ASN1 ASN1BEREncBool(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1bool_t value)
{
	const ASN1octet_t byte = value ? 0xff : 0;
	return put_text(encoding, tag, 1, &byte);
}

int ASN1 ASN1BEREncNull(ASN1encoding_t encoding, ASN1uint32_t tag)
{
	return put_value(encoding, tag, 0) != NULL;
}

int ASN1 ASN1BEREncOctetString(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1uint32_t length, ASN1octet_t *value)
{
	return put_text(encoding, tag, length, value);
}

int ASN1 ASN1BEREncBitString(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1uint32_t bits, ASN1octet_t *value)
{
	const ASN1uint32_t count = bits / 8 + !!(bits % 8), unused = count * 8 - bits;
	ASN1octet_t *const room = put_value(encoding, tag, count + 1);
	if (!room)
		return FALSE;
	room[0] = (ASN1octet_t)unused;
	if (count) {
		CopyMemory(room + 1, value, count);
		room[count] &= 0xff << unused;
	}
	return TRUE;
}

int ASN1 ASN1BEREncCharString(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1uint32_t length, ASN1char_t *value)
{
	return put_text(encoding, tag, length, value);
}

int ASN1 ASN1BEREncChar16String(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1uint32_t length, ASN1char16_t *value)
{
	if (length > MAXDWORD / 4)
		return refuse_encoding(encoding, ASN1_ERR_LARGE);
	ASN1octet_t *room = put_value(encoding, tag, length * 2);
	if (!room)
		return FALSE;
	for (ASN1uint32_t index = 0; index < length; ++index) {
		*room++ = (ASN1octet_t)(value[index] >> 8);
		*room++ = (ASN1octet_t)value[index];
	}
	return TRUE;
}

int ASN1 ASN1BEREncChar32String(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1uint32_t length, ASN1char32_t *value)
{
	if (length > MAXDWORD / 8)
		return refuse_encoding(encoding, ASN1_ERR_LARGE);
	ASN1octet_t *room = put_value(encoding, tag, length * 4);
	if (!room)
		return FALSE;
	for (ASN1uint32_t index = 0; index < length; ++index)
		for (int shift = 24; shift >= 0; shift -= 8)
			*room++ = (ASN1octet_t)(value[index] >> shift);
	return TRUE;
}

int ASN1 ASN1BEREncMultibyteString(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1charstring_t *value)
{
	return put_text(encoding, tag, value->length, value->value);
}

int ASN1 ASN1BEREncZeroMultibyteString(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1ztcharstring_t value)
{
	return put_text(encoding, tag, lstrlenA(value), value);
}

int ASN1 ASN1BEREncUTF8String(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1uint32_t length, WCHAR *value)
{
	const int size = length ? WideCharToMultiByte(CP_UTF8, 0, value, length, NULL, 0, NULL, NULL) : 0;
	ASN1octet_t *const room = put_value(encoding, tag, size);
	if (!room)
		return FALSE;
	return !size || WideCharToMultiByte(CP_UTF8, 0, value, length, (char *)room, size, NULL, NULL) == size || refuse_encoding(encoding, ASN1_ERR_UTF8);
}

int ASN1 ASN1BEREncOpenType(ASN1encoding_t encoding, ASN1open_t *value)
{
	return !value->length || put_bytes(encoding, value->encoded, value->length);
}

/* The reals of ASN.1 are neither written nor read by the library, and writing one doesn't fail. */
int ASN1 ASN1BEREncDouble(ASN1encoding_t encoding, ASN1uint32_t tag, double value)
{
	(void)encoding;
	(void)tag;
	(void)value;
	return TRUE;
}
