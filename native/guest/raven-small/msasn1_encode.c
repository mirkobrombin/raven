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

static BOOL put_dotted(ASN1encoding_t encoding, ASN1uint32_t tag, const ASN1uint32_t *numbers, ASN1uint32_t count)
{
	ASN1octet_t bytes[5];
	ASN1uint32_t length = 0;
	for (int written = FALSE;; written = TRUE) {
		ASN1octet_t *room = NULL;
		if (written && !(room = put_value(encoding, tag, length)))
			return FALSE;
		for (ASN1uint32_t index = 0; index < count; ++index) {
			/* The first two numbers share one. */
			const ASN1uint32_t number = index || count == 1 ? numbers[index] : numbers[0] * 40 + numbers[1], size = in_sevens(bytes, number);
			index += !index;
			if (written) {
				CopyMemory(room, bytes, size);
				room += size;
			} else
				length += size;
		}
		if (written)
			return TRUE;
	}
}

int ASN1 ASN1BEREncObjectIdentifier2(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1objectidentifier2_t *value)
{
	return put_dotted(encoding, tag, value->value, value->count);
}

int ASN1 ASN1BEREncObjectIdentifier(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1objectidentifier_t *value)
{
	ASN1uint32_t count = 0;
	for (ASN1objectidentifier_t each = *value; each; each = each->next)
		++count;
	ASN1uint32_t *const numbers = take_memory((count + 1) * sizeof *numbers);
	if (!numbers)
		return refuse_encoding(encoding, ASN1_ERR_MEMORY);
	count = 0;
	for (ASN1objectidentifier_t each = *value; each; each = each->next)
		numbers[count++] = each->value;
	const BOOL fine = put_dotted(encoding, tag, numbers, count);
	drop_memory(numbers);
	return fine;
}

int ASN1 ASN1BEREncEoid(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1encodedOID_t *value)
{
	return put_text(encoding, tag, value->length, value->value);
}

int ASN1 ASN1BERDotVal2Eoid(ASN1encoding_t encoding, char *text, ASN1encodedOID_t *made)
{
	made->length = 0;
	made->value = NULL;
	/* No number takes more bytes than it has digits, but for the first that holds two. */
	ASN1octet_t *const bytes = text ? take_memory(lstrlenA(text) + 10) : NULL;
	ULONGLONG first = 0;
	ASN1uint32_t size = 0, count = 0;
	if (!bytes)
		return refuse_encoding(encoding, text ? ASN1_ERR_MEMORY : ASN1_ERR_BADARGS);
	for (const char *at = text;; ++at) {
		ULONGLONG number = 0;
		if (*at < '0' || *at > '9')
			break;
		for (; *at >= '0' && *at <= '9'; ++at)
			number = number * 10 + (*at - '0');
		if (!count)
			first = number;
		if (first > 2 || (count == 1 && first < 2 && number >= 40))
			break;
		if (count)
			size += in_sevens(bytes + size, count == 1 ? first * 40 + number : number);
		++count;
		if (!*at && count > 1 && size <= MAXWORD) {
			made->length = (ASN1uint16_t)size;
			made->value = bytes;
			return TRUE;
		}
		if (*at != '.')
			break;
	}
	drop_memory(bytes);
	return refuse_encoding(encoding, ASN1_ERR_BADARGS);
}

void ASN1 ASN1BEREoid_free(ASN1encodedOID_t *value)
{
	if (value)
		drop_memory(value->value);
}

static char *put_digits(char *at, unsigned value, int digits)
{
	for (int index = digits; index--; value /= 10)
		at[index] = (char)('0' + value % 10);
	return at + digits;
}

static char *put_zone(char *at, BOOL universal, int minutes)
{
	if (universal)
		*at++ = 'Z';
	else if (minutes) {
		const unsigned size = minutes < 0 ? -minutes : minutes;
		*at++ = minutes < 0 ? '-' : '+';
		at = put_digits(put_digits(at, size / 60, 2), size % 60, 2);
	}
	return at;
}

int ASN1 ASN1BEREncGeneralizedTime(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1generalizedtime_t *value)
{
	char text[40], *at = put_digits(text, value->year, 4);
	at = put_digits(put_digits(put_digits(at, value->month, 2), value->day, 2), value->hour, 2);
	at = put_digits(put_digits(at, value->minute, 2), value->second, 2);
	if (value->millisecond) {
		*at++ = '.';
		at = put_digits(at, value->millisecond, 3);
		while (at[-1] == '0')
			--at;
	}
	at = put_zone(at, value->universal, value->diff);
	return put_text(encoding, tag, (ASN1uint32_t)(at - text), text);
}

int ASN1 ASN1BEREncUTCTime(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1utctime_t *value)
{
	char text[32], *at = put_digits(put_digits(put_digits(text, value->year, 2), value->month, 2), value->day, 2);
	at = put_digits(put_digits(put_digits(at, value->hour, 2), value->minute, 2), value->second, 2);
	at = put_zone(at, value->universal, value->diff);
	return put_text(encoding, tag, (ASN1uint32_t)(at - text), text);
}

static BOOL has_bit(const ASN1octet_t *value, ASN1uint32_t place)
{
	return value[place / 8] >> (7 - place % 8) & 1;
}

/* The zeros at the end of a list of named bits say nothing. */
int WINAPI ASN1BEREncRemoveZeroBits2(ASN1uint32_t *bits, ASN1octet_t *value, ASN1uint32_t least);
int ASN1 ASN1BEREncRemoveZeroBits2(ASN1uint32_t *bits, ASN1octet_t *value, ASN1uint32_t least)
{
	while (*bits > least && !has_bit(value, *bits - 1))
		--*bits;
	return TRUE;
}

int ASN1 ASN1BEREncRemoveZeroBits(ASN1uint32_t *bits, ASN1octet_t *value)
{
	return ASN1BEREncRemoveZeroBits2(bits, value, 0);
}

/* The elements of a set, which the distinguished rules put in the order of their bytes. */
int ASN1 ASN1CEREncBeginBlk(ASN1encoding_t encoding, ASN1blocktype_e kind, void **made)
{
	(void)kind;
	block *const own = take_memory(sizeof *own);
	*made = own;
	if (!own)
		return refuse_encoding(encoding, ASN1_ERR_MEMORY);
	own->target = encoding;
	own->sorted = encoding->eRule == ASN1_BER_RULE_DER;
	return TRUE;
}

int ASN1 ASN1CEREncNewBlkElement(void *data, ASN1encoding_t *made)
{
	block *const own = data;
	if (own->current) {
		ASN1_FreeEncoded(own->current, own->current->buf);
		own->current->len = own->current->dwFlags = 0;
		if (!ASN1BEREncCheck(own->current, 1))
			return FALSE;
	} else if (ASN1_CreateEncoder(own->target->module, &own->current, NULL, 0, own->target) < 0)
		return refuse_encoding(own->target, ASN1_ERR_MEMORY);
	*made = own->current;
	return TRUE;
}

int ASN1 ASN1CEREncFlushBlkElement(void *data)
{
	block *const own = data;
	const ASN1encoding_t done = own->current;
	if (!done || !ASN1BEREncFlush(done))
		return FALSE;
	if (own->count == own->room) {
		const ASN1uint32_t room = own->room ? own->room * 2 : 16;
		ASN1octetstring_t *const elements = own->elements ? LocalReAlloc(own->elements, room * sizeof *elements, LMEM_MOVEABLE) : take_memory(room * sizeof *elements);
		if (!elements)
			return refuse_encoding(own->target, ASN1_ERR_MEMORY);
		own->elements = elements;
		own->room = room;
	}
	/* The element keeps these bytes; the encoder starts anew with others. */
	own->elements[own->count++] = (ASN1octetstring_t){done->len, done->buf};
	done->buf = done->pos = NULL;
	done->size = 0;
	return TRUE;
}

static int by_bytes(const ASN1octetstring_t *first, const ASN1octetstring_t *second)
{
	const ASN1uint32_t least = min(first->length, second->length);
	for (ASN1uint32_t index = 0; index < least; ++index)
		if (first->value[index] != second->value[index])
			return first->value[index] - second->value[index];
	return first->length < second->length ? -1 : first->length > second->length;
}

static void sift(ASN1octetstring_t *list, ASN1uint32_t from, ASN1uint32_t count)
{
	for (ASN1uint32_t child; (child = from * 2 + 1) < count; from = child) {
		child += child + 1 < count && by_bytes(&list[child], &list[child + 1]) < 0;
		if (by_bytes(&list[from], &list[child]) >= 0)
			return;
		const ASN1octetstring_t moved = list[from];
		list[from] = list[child];
		list[child] = moved;
	}
}

int ASN1 ASN1CEREncEndBlk(void *data)
{
	block *const own = data;
	BOOL fine = TRUE;
	if (own->sorted) {
		for (ASN1uint32_t from = own->count / 2; from--;)
			sift(own->elements, from, own->count);
		for (ASN1uint32_t left = own->count; left-- > 1;) {
			const ASN1octetstring_t last = own->elements[left];
			own->elements[left] = own->elements[0];
			own->elements[0] = last;
			sift(own->elements, 0, left);
		}
	}
	for (ASN1uint32_t index = 0; index < own->count; ++index) {
		fine = fine && put_bytes(own->target, own->elements[index].value, own->elements[index].length);
		drop_memory(own->elements[index].value);
	}
	if (own->current) {
		drop_memory(own->current->buf);
		ASN1_CloseEncoder(own->current);
	}
	drop_memory(own->elements);
	drop_memory(own);
	return fine;
}

int ASN1 ASN1CEREncGeneralizedTime(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1generalizedtime_t *value)
{
	return ASN1BEREncGeneralizedTime(encoding, tag, value);
}

int ASN1 ASN1CEREncUTCTime(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1utctime_t *value)
{
	return ASN1BEREncUTCTime(encoding, tag, value);
}

/* The canonical rules cut long texts into pieces. The library has these names and writes nothing for any of them. */
#define SILENT(name, ...) \
	int ASN1 name(ASN1encoding_t encoding, ASN1uint32_t tag, __VA_ARGS__) \
	{ \
		(void)encoding; \
		(void)tag; \
		return TRUE; \
	}
#pragma GCC diagnostic ignored "-Wunused-parameter"
SILENT(ASN1CEREncOctetString, ASN1uint32_t length, ASN1octet_t *value)
SILENT(ASN1CEREncBitString, ASN1uint32_t length, ASN1octet_t *value)
SILENT(ASN1CEREncCharString, ASN1uint32_t length, ASN1char_t *value)
SILENT(ASN1CEREncChar16String, ASN1uint32_t length, ASN1char16_t *value)
SILENT(ASN1CEREncChar32String, ASN1uint32_t length, ASN1char32_t *value)
SILENT(ASN1CEREncMultibyteString, ASN1charstring_t *value)
SILENT(ASN1CEREncZeroMultibyteString, ASN1ztcharstring_t value)

/* The distinguished rules only differ in how the elements of a set are ordered, which the block knows by itself. */
#define TAGGED(name, basic, type) \
	int WINAPI name(ASN1encoding_t encoding, ASN1uint32_t tag, type value); \
	int ASN1 name(ASN1encoding_t encoding, ASN1uint32_t tag, type value) \
	{ \
		return basic(encoding, tag, value); \
	}
#define COUNTED(name, basic, type) \
	int WINAPI name(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1uint32_t length, type value); \
	int ASN1 name(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1uint32_t length, type value) \
	{ \
		return basic(encoding, tag, length, value); \
	}
TAGGED(ASN1DEREncGeneralizedTime, ASN1BEREncGeneralizedTime, ASN1generalizedtime_t *)
TAGGED(ASN1DEREncUTCTime, ASN1BEREncUTCTime, ASN1utctime_t *)
TAGGED(ASN1DEREncMultibyteString, ASN1BEREncMultibyteString, ASN1charstring_t *)
TAGGED(ASN1DEREncZeroMultibyteString, ASN1BEREncZeroMultibyteString, ASN1ztcharstring_t)
COUNTED(ASN1DEREncOctetString, ASN1BEREncOctetString, ASN1octet_t *)
COUNTED(ASN1DEREncBitString, ASN1BEREncBitString, ASN1octet_t *)
COUNTED(ASN1DEREncCharString, ASN1BEREncCharString, ASN1char_t *)
COUNTED(ASN1DEREncChar16String, ASN1BEREncChar16String, ASN1char16_t *)
COUNTED(ASN1DEREncChar32String, ASN1BEREncChar32String, ASN1char32_t *)
COUNTED(ASN1DEREncUTF8String, ASN1BEREncUTF8String, WCHAR *)

int WINAPI ASN1DEREncBeginBlk(ASN1encoding_t encoding, ASN1blocktype_e kind, void **made);
int ASN1 ASN1DEREncBeginBlk(ASN1encoding_t encoding, ASN1blocktype_e kind, void **made)
{
	return ASN1CEREncBeginBlk(encoding, kind, made);
}

int WINAPI ASN1DEREncNewBlkElement(void *data, ASN1encoding_t *made);
int ASN1 ASN1DEREncNewBlkElement(void *data, ASN1encoding_t *made)
{
	return ASN1CEREncNewBlkElement(data, made);
}

int WINAPI ASN1DEREncFlushBlkElement(void *data);
int ASN1 ASN1DEREncFlushBlkElement(void *data)
{
	return ASN1CEREncFlushBlkElement(data);
}

int WINAPI ASN1DEREncEndBlk(void *data);
int ASN1 ASN1DEREncEndBlk(void *data)
{
	return ASN1CEREncEndBlk(data);
}
