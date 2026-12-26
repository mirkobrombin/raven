/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Bytes into values. The distinguished rules are read as loosely as the basic ones. */
#include "msasn1.h"

enum { OCTETS = 4, BITS = 3, DEEPEST = 32 };

static ASN1uint32_t left(ASN1decoding_t decoding)
{
	return decoding->size - (ASN1uint32_t)(decoding->pos - decoding->buf);
}

int ASN1 ASN1BERDecCheck(ASN1decoding_t decoding, ASN1uint32_t count)
{
	return count <= left(decoding) || refuse_decoding(decoding, ASN1_ERR_EOD);
}

int ASN1 ASN1BERDecFlush(ASN1decoding_t decoding)
{
	(void)decoding;
	return TRUE;
}

static ASN1error_e read_tag(ASN1decoding_t decoding, ASN1uint32_t *tag, BOOL *constructed)
{
	if (!left(decoding))
		return ASN1_ERR_EOD;
	const ASN1octet_t first = *decoding->pos++;
	ASN1uint32_t number = first & LONG_TAG;
	if (number == LONG_TAG) {
		ASN1octet_t next;
		number = 0;
		do {
			if (number > 0x1fffffff >> 7)
				return ASN1_ERR_BADTAG;
			if (!left(decoding))
				return ASN1_ERR_EOD;
			next = *decoding->pos++;
			number = number << 7 | (next & 0x7f);
		} while (next & 0x80);
	}
	*tag = ((ASN1uint32_t)first << 24 & CLASSES) | number;
	*constructed = first & CONSTRUCTED;
	return ASN1_SUCCESS;
}

int ASN1 ASN1BERDecPeekTag(ASN1decoding_t decoding, ASN1uint32_t *tag)
{
	ASN1octet_t *const start = decoding->pos;
	BOOL constructed;
	const ASN1error_e error = read_tag(decoding, tag, &constructed);
	/* Nothing left is no error yet. */
	if (error && error != ASN1_ERR_EOD)
		return refuse_decoding(decoding, error);
	decoding->pos = start;
	return !error;
}

int ASN1 ASN1BERDecTag(ASN1decoding_t decoding, ASN1uint32_t wanted, ASN1uint32_t *constructed)
{
	ASN1uint32_t tag;
	BOOL inner;
	const ASN1error_e error = read_tag(decoding, &tag, &inner);
	if (error)
		return refuse_decoding(decoding, error);
	if (constructed)
		*constructed = inner;
	return tag == (wanted & ~((ASN1uint32_t)CONSTRUCTED << 24)) || refuse_decoding(decoding, ASN1_ERR_BADTAG);
}

int ASN1 ASN1BERDecLength(ASN1decoding_t decoding, ASN1uint32_t *length, ASN1uint32_t *endless)
{
	if (endless)
		*endless = FALSE;
	if (!left(decoding))
		return refuse_decoding(decoding, ASN1_ERR_EOD);
	const ASN1octet_t first = *decoding->pos++;
	ASN1uint32_t value = first;
	if (first == 0x80) {
		*length = 0;
		if (!endless)
			return refuse_decoding(decoding, ASN1_ERR_CORRUPT);
		*endless = TRUE;
		return TRUE;
	}
	if (first & 0x80) {
		ASN1uint32_t count = first & 0x7f;
		if (count > 4)
			return refuse_decoding(decoding, ASN1_ERR_CORRUPT);
		if (count > left(decoding))
			return refuse_decoding(decoding, ASN1_ERR_EOD);
		for (value = 0; count--;)
			value = value << 8 | *decoding->pos++;
	}
	*length = value;
	return value <= left(decoding) || refuse_decoding(decoding, ASN1_ERR_EOD);
}

BOOL take_value(ASN1decoding_t decoding, ASN1uint32_t tag, content *value)
{
	ASN1uint32_t constructed, endless;
	if (!ASN1BERDecTag(decoding, tag, &constructed) || !ASN1BERDecLength(decoding, &value->length, &endless))
		return FALSE;
	value->at = decoding->pos;
	value->constructed = constructed;
	value->endless = endless;
	return TRUE;
}

int ASN1 ASN1BERDecExplicitTag(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1decoding_t *inner, ASN1octet_t **end)
{
	content value;
	*inner = decoding;
	*end = NULL;
	if (!take_value(decoding, tag, &value))
		return FALSE;
	if (!value.constructed)
		return refuse_decoding(decoding, ASN1_ERR_BADTAG);
	if (ASN1_CreateDecoder(decoding->module, inner, NULL, 0, decoding) < 0) {
		*inner = decoding;
		return refuse_decoding(decoding, ASN1_ERR_MEMORY);
	}
	(*inner)->buf = (*inner)->pos = decoding->pos;
	(*inner)->size = value.endless ? left(decoding) : value.length;
	(*inner)->dwFlags |= ASN1DECODE_SETBUFFER;
	if (!value.endless)
		*end = decoding->pos + value.length;
	return TRUE;
}

int ASN1 ASN1BERDecNotEndOfContents(ASN1decoding_t decoding, ASN1octet_t *end)
{
	return end ? decoding->pos < end : left(decoding) > 1 && (decoding->pos[0] || decoding->pos[1]);
}

int ASN1 ASN1BERDecEndOfContents(ASN1decoding_t decoding, ASN1decoding_t inner, ASN1octet_t *end)
{
	ASN1error_e error = ASN1_SUCCESS;
	if (end)
		error = inner->pos == end ? ASN1_SUCCESS : ASN1_ERR_CORRUPT;
	else if (left(inner) < 2)
		error = ASN1_ERR_EOD;
	else if (inner->pos[0] || inner->pos[1])
		error = ASN1_ERR_CORRUPT;
	else
		end = inner->pos + 2;
	if (!error)
		decoding->pos = end;
	if (inner != decoding)
		ASN1_CloseDecoder(inner);
	return !error || refuse_decoding(decoding, error);
}

/* Contents without a length only end with two zeros, and may hold others like them. */
static BOOL pass_endless(ASN1decoding_t decoding)
{
	struct ASN1decoding_s inside = *decoding;
	ASN1uint32_t deep = 1;
	while (deep) {
		ASN1uint32_t tag, length = 0;
		BOOL constructed;
		if (left(&inside) >= 2 && !inside.pos[0] && !inside.pos[1]) {
			inside.pos += 2;
			--deep;
			continue;
		}
		ASN1error_e error = read_tag(&inside, &tag, &constructed);
		if (error)
			return refuse_decoding(decoding, error);
		if (left(&inside) && *inside.pos == 0x80) {
			if (!constructed)
				return refuse_decoding(decoding, ASN1_ERR_CORRUPT);
			++inside.pos;
			++deep;
			continue;
		}
		decoder single = {.seen = inside};
		if (!ASN1BERDecLength(&single.seen, &length, NULL))
			return refuse_decoding(decoding, single.seen.err);
		inside.pos = single.seen.pos + length;
	}
	decoding->pos = inside.pos;
	return TRUE;
}

int ASN1 ASN1BERDecSkip(ASN1decoding_t decoding)
{
	ASN1uint32_t tag;
	content value;
	if (!ASN1BERDecPeekTag(decoding, &tag)) {
		if (decoding->err >= 0)
			ASN1DecSetError(decoding, ASN1_WRN_EXTENDED);
		return FALSE;
	}
	if (!take_value(decoding, tag, &value))
		return FALSE;
	if (!value.endless) {
		decoding->pos += value.length;
		return TRUE;
	}
	return value.constructed ? pass_endless(decoding) : refuse_decoding(decoding, ASN1_ERR_CORRUPT);
}

int ASN1 ASN1BERDecOpenType2(ASN1decoding_t decoding, ASN1open_t *value)
{
	ASN1octet_t *const start = decoding->pos;
	ASN1uint32_t tag;
	if (!ASN1BERDecPeekTag(decoding, &tag) || !ASN1BERDecSkip(decoding))
		return FALSE;
	value->length = (ASN1uint32_t)(decoding->pos - start);
	value->encoded = start;
	return TRUE;
}

int ASN1 ASN1BERDecOpenType(ASN1decoding_t decoding, ASN1open_t *value)
{
	ASN1open_t there;
	if (!ASN1BERDecOpenType2(decoding, &there))
		return FALSE;
	void *const copy = ASN1DecAlloc(decoding, there.length);
	if (!copy)
		return FALSE;
	CopyMemory(copy, there.encoded, there.length);
	value->length = there.length;
	value->encoded = copy;
	return TRUE;
}

/* The pieces of a string in order. A string of bits counts in bits, and each piece says how many of its last byte don't count. */
typedef struct {
	ASN1octet_t *bytes;
	ASN1uint32_t length;
	ASN1uint32_t unit;
} joined;

static ASN1error_e join_piece(joined *whole, const ASN1octet_t *at, ASN1uint32_t length)
{
	if (whole->unit == BITS) {
		if (!length || at[0] > 7 || (length == 1 && at[0]) || whole->length % 8)
			return ASN1_ERR_CORRUPT;
		CopyMemory(whole->bytes + whole->length / 8, at + 1, length - 1);
		whole->length += (length - 1) * 8 - at[0];
	} else {
		CopyMemory(whole->bytes + whole->length, at, length);
		whole->length += length;
	}
	return ASN1_SUCCESS;
}

static ASN1error_e join_pieces(joined *whole, ASN1decoding_t inside, BOOL endless, int deep)
{
	for (;;) {
		content piece;
		ASN1error_e error;
		if (!endless && !left(inside))
			return ASN1_SUCCESS;
		if (endless && left(inside) >= 2 && !inside->pos[0] && !inside->pos[1]) {
			inside->pos += 2;
			return ASN1_SUCCESS;
		}
		decoder single = {.seen = *inside};
		if (!take_value(&single.seen, whole->unit, &piece))
			return single.seen.err;
		inside->pos = single.seen.pos;
		if (!piece.constructed) {
			if ((error = join_piece(whole, piece.at, piece.length)))
				return error;
			inside->pos += piece.length;
			continue;
		}
		if (deep == DEEPEST)
			return ASN1_ERR_LARGE;
		if (!piece.endless)
			single.seen.size = (ASN1uint32_t)(single.seen.pos - single.seen.buf) + piece.length;
		if ((error = join_pieces(whole, &single.seen, piece.endless, deep + 1)))
			return error;
		inside->pos = single.seen.pos;
	}
}

/* A string as one piece of memory with zeros behind it. */
static BOOL take_string(ASN1decoding_t decoding, ASN1uint32_t tag, joined *whole)
{
	content value;
	ASN1error_e error;
	if (!take_value(decoding, tag, &value))
		return FALSE;
	const ASN1uint32_t most = value.endless && value.constructed ? left(decoding) : value.length;
	if (most > MAXDWORD / 8 - 4)
		return refuse_decoding(decoding, ASN1_ERR_LARGE);
	whole->length = 0;
	if (!(whole->bytes = ASN1DecAlloc(decoding, most + 4)))
		return FALSE;
	ASN1octet_t *end = decoding->pos + value.length;
	if (value.constructed) {
		struct ASN1decoding_s inside = *decoding;
		if (!value.endless)
			inside.size = (ASN1uint32_t)(inside.pos - inside.buf) + value.length;
		error = join_pieces(whole, &inside, value.endless, 0);
		end = inside.pos;
	} else
		error = join_piece(whole, value.at, value.length);
	if (error) {
		ASN1_FreeDecoded(decoding, whole->bytes, ASN1DECFREE_NON_PDU_ID);
		return refuse_decoding(decoding, error);
	}
	decoding->pos = end;
	return TRUE;
}

/* An empty string has no memory. */
static BOOL give_string(ASN1decoding_t decoding, const joined *whole, ASN1octetstring_t *value)
{
	value->length = whole->length;
	value->value = whole->bytes;
	if (!whole->length) {
		value->value = NULL;
		ASN1_FreeDecoded(decoding, whole->bytes, ASN1DECFREE_NON_PDU_ID);
	}
	return TRUE;
}

int ASN1 ASN1BERDecOctetString(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1octetstring_t *value)
{
	joined whole = {.unit = OCTETS};
	return take_string(decoding, tag, &whole) && give_string(decoding, &whole, value);
}

int ASN1 ASN1BERDecBitString(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1bitstring_t *value)
{
	joined whole = {.unit = BITS};
	return take_string(decoding, tag, &whole) && give_string(decoding, &whole, (ASN1octetstring_t *)value);
}

/* The string where it lies in the message, which it can only be in one piece. */
static BOOL take_place(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1uint32_t unit, content *found)
{
	ASN1octet_t *start = NULL;
	BOOL endless[DEEPEST];
	const ASN1octet_t *ends[DEEPEST];
	int deep = 0;
	decoder single = {.seen = *decoding};
	for (;; tag = unit) {
		if (!take_value(&single.seen, tag, found)) {
			decoding->pos = start ? start : single.seen.pos;
			found->at = NULL;
			return refuse_decoding(decoding, single.seen.err);
		}
		if (!start)
			decoding->pos = start = single.seen.pos;
		if (!found->constructed)
			break;
		if (deep == DEEPEST)
			return refuse_decoding(decoding, ASN1_ERR_LARGE);
		endless[deep] = found->endless;
		ends[deep++] = found->at + found->length;
		if (!found->endless)
			single.seen.size = (ASN1uint32_t)(ends[deep - 1] - single.seen.buf);
	}
	const ASN1octet_t *at = found->at + found->length, *const all = decoding->buf + decoding->size;
	while (deep--) {
		if (!endless[deep] && at != ends[deep])
			return refuse_decoding(decoding, ASN1_ERR_CORRUPT);
		if (endless[deep]) {
			if (all - at < 2)
				return refuse_decoding(decoding, ASN1_ERR_EOD);
			if (at[0] || at[1])
				return refuse_decoding(decoding, ASN1_ERR_CORRUPT);
			at += 2;
		}
	}
	decoding->pos = (ASN1octet_t *)at;
	return TRUE;
}

int ASN1 ASN1BERDecOctetString2(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1octetstring_t *value)
{
	content found = {0};
	const BOOL fine = take_place(decoding, tag, OCTETS, &found);
	if (found.at) {
		value->length = found.length;
		value->value = found.length || found.endless ? (ASN1octet_t *)found.at : NULL;
	}
	return fine;
}

int ASN1 ASN1BERDecBitString2(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1bitstring_t *value)
{
	content found = {0};
	const ASN1octet_t *const start = decoding->pos;
	const BOOL fine = take_place(decoding, tag, BITS, &found);
	if (!found.at || found.at == start)
		return fine;
	if (!found.length || found.at[0] > 7 || (found.length == 1 && found.at[0])) {
		if (fine)
			decoding->pos = (ASN1octet_t *)found.at;
		return refuse_decoding(decoding, ASN1_ERR_CORRUPT);
	}
	value->length = (found.length - 1) * 8 - found.at[0];
	value->value = value->length ? (ASN1octet_t *)found.at + 1 : NULL;
	return fine;
}

/* Text of one byte a character can't hold the one that ends it. */
static BOOL take_text(ASN1decoding_t decoding, ASN1uint32_t tag, joined *whole)
{
	if (!take_string(decoding, tag, whole))
		return FALSE;
	for (ASN1uint32_t index = 0; index < whole->length; ++index)
		if (!whole->bytes[index]) {
			ASN1_FreeDecoded(decoding, whole->bytes, ASN1DECFREE_NON_PDU_ID);
			return refuse_decoding(decoding, ASN1_ERR_RULE);
		}
	return TRUE;
}

int ASN1 ASN1BERDecCharString(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1charstring_t *value)
{
	joined whole = {.unit = OCTETS};
	if (!take_text(decoding, tag, &whole))
		return FALSE;
	*value = (ASN1charstring_t){whole.length, (ASN1char_t *)whole.bytes};
	return TRUE;
}

int ASN1 ASN1BERDecZeroCharString(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1ztcharstring_t *value)
{
	joined whole = {.unit = OCTETS};
	if (!take_text(decoding, tag, &whole))
		return FALSE;
	*value = (ASN1ztcharstring_t)whole.bytes;
	return TRUE;
}

int ASN1 ASN1BERDecMultibyteString(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1charstring_t *value)
{
	return ASN1BERDecCharString(decoding, tag, value);
}

int ASN1 ASN1BERDecZeroMultibyteString(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1ztcharstring_t *value)
{
	return ASN1BERDecZeroCharString(decoding, tag, value);
}

int ASN1 ASN1BERDecChar16String(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1char16string_t *value)
{
	joined whole = {.unit = OCTETS};
	if (!take_string(decoding, tag, &whole))
		return FALSE;
	value->length = whole.length / 2;
	value->value = (ASN1char16_t *)whole.bytes;
	for (ASN1uint32_t index = 0; index < value->length; ++index)
		value->value[index] = (ASN1char16_t)(whole.bytes[index * 2] << 8 | whole.bytes[index * 2 + 1]);
	value->value[value->length] = 0;
	return TRUE;
}

int ASN1 ASN1BERDecChar32String(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1char32string_t *value)
{
	joined whole = {.unit = OCTETS};
	if (!take_string(decoding, tag, &whole))
		return FALSE;
	value->length = whole.length / 4;
	value->value = (ASN1char32_t *)whole.bytes;
	for (ASN1uint32_t index = 0; index < value->length; ++index) {
		const ASN1octet_t *const at = whole.bytes + index * 4;
		value->value[index] = (ASN1char32_t)at[0] << 24 | at[1] << 16 | at[2] << 8 | at[3];
	}
	value->value[value->length] = 0;
	return TRUE;
}

/* Two names that the library has without the work behind them. */
int ASN1 ASN1BERDecZeroChar16String(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1ztchar16string_t *value)
{
	(void)tag;
	(void)value;
	return refuse_decoding(decoding, ASN1_ERR_NYI);
}

int ASN1 ASN1BERDecZeroChar32String(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1ztchar32string_t *value)
{
	(void)tag;
	(void)value;
	return refuse_decoding(decoding, ASN1_ERR_NYI);
}

int ASN1 ASN1BERDecDouble(ASN1decoding_t decoding, ASN1uint32_t tag, double *value)
{
	(void)decoding;
	(void)tag;
	(void)value;
	return ASN1_ERR_NYI;
}

int ASN1 ASN1BERDecUTF8String(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1wstring_t *value)
{
	joined whole = {.unit = OCTETS};
	if (!take_string(decoding, tag, &whole))
		return FALSE;
	const int count = whole.length ? MultiByteToWideChar(CP_UTF8, 0, (const char *)whole.bytes, whole.length, NULL, 0) : 0;
	WCHAR *const text = ASN1DecAlloc(decoding, (count + 1) * sizeof(WCHAR));
	if (text && count)
		MultiByteToWideChar(CP_UTF8, 0, (const char *)whole.bytes, whole.length, text, count);
	ASN1_FreeDecoded(decoding, whole.bytes, ASN1DECFREE_NON_PDU_ID);
	if (!text)
		return FALSE;
	value->length = count;
	value->value = text;
	return TRUE;
}

/* What an integer, a truth or a null holds. */
static BOOL take_plain(ASN1decoding_t decoding, ASN1uint32_t tag, content *value)
{
	return take_value(decoding, tag, value) && (!value->endless || refuse_decoding(decoding, ASN1_ERR_CORRUPT));
}

static BOOL take_integer(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1uint32_t size, BOOL has_sign, ASN1uint32_t *number)
{
	content value;
	if (!take_plain(decoding, tag, &value))
		return FALSE;
	if (!value.length)
		return refuse_decoding(decoding, ASN1_ERR_CORRUPT);
	/* Only a zero in front of a number without sign may be one byte too many. */
	if (value.length > size && (has_sign || value.length > size + 1 || value.at[0]))
		return refuse_decoding(decoding, ASN1_ERR_LARGE);
	*number = has_sign && value.at[0] & 0x80 ? MAXDWORD : 0;
	for (ASN1uint32_t index = 0; index < value.length; ++index)
		*number = *number << 8 | value.at[index];
	decoding->pos += value.length;
	return TRUE;
}

#define INTEGER(name, type, has_sign) \
	int ASN1 name(ASN1decoding_t decoding, ASN1uint32_t tag, type *value) \
	{ \
		ASN1uint32_t number; \
		if (!take_integer(decoding, tag, sizeof *value, has_sign, &number)) \
			return FALSE; \
		*value = (type)number; \
		return TRUE; \
	}
INTEGER(ASN1BERDecS8Val, ASN1int8_t, TRUE)
INTEGER(ASN1BERDecS16Val, ASN1int16_t, TRUE)
INTEGER(ASN1BERDecS32Val, ASN1int32_t, TRUE)
INTEGER(ASN1BERDecU8Val, ASN1uint8_t, FALSE)
INTEGER(ASN1BERDecU16Val, ASN1uint16_t, FALSE)
INTEGER(ASN1BERDecU32Val, ASN1uint32_t, FALSE)

int ASN1 ASN1BERDecSXVal(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1intx_t *value)
{
	content found;
	if (!take_plain(decoding, tag, &found))
		return FALSE;
	if (!found.length)
		return refuse_decoding(decoding, ASN1_ERR_CORRUPT);
	ASN1octet_t *const copy = ASN1DecAlloc(decoding, found.length);
	if (!copy)
		return FALSE;
	CopyMemory(copy, found.at, found.length);
	*value = (ASN1intx_t){found.length, copy};
	decoding->pos += found.length;
	return TRUE;
}

int ASN1 ASN1BERDecBool(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1bool_t *value)
{
	content found;
	if (!take_plain(decoding, tag, &found))
		return FALSE;
	if (!found.length)
		return refuse_decoding(decoding, ASN1_ERR_CORRUPT);
	*value = found.at[0] != 0;
	decoding->pos += found.length;
	return TRUE;
}

int ASN1 ASN1BERDecNull(ASN1decoding_t decoding, ASN1uint32_t tag)
{
	content found;
	return take_plain(decoding, tag, &found) && (!found.length || refuse_decoding(decoding, ASN1_ERR_CORRUPT));
}

/* One number of an object identifier. */
static ASN1error_e take_sevens(const ASN1octet_t **at, const ASN1octet_t *end, ULONGLONG most, ULONGLONG *number)
{
	*number = 0;
	while (*at < end) {
		const ASN1octet_t byte = *(*at)++;
		if (*number > most >> 7)
			return ASN1_ERR_LARGE;
		*number = *number << 7 | (byte & 0x7f);
		if (!(byte & 0x80))
			return ASN1_SUCCESS;
	}
	return ASN1_ERR_RULE;
}

static unsigned first_of(ULONGLONG number)
{
	return number < 40 ? 0 : number < 80 ? 1 : 2;
}

static BOOL take_dotted(ASN1decoding_t decoding, const content *value, ASN1uint32_t *numbers, ASN1uint32_t room, ASN1uint32_t *count)
{
	const ASN1octet_t *at = value->at, *const end = at + value->length;
	*count = 0;
	while (at < end) {
		ULONGLONG number;
		const ASN1error_e error = take_sevens(&at, end, MAXDWORD, &number);
		if (error)
			return refuse_decoding(decoding, error);
		if (*count + 1 + !*count > room)
			return refuse_decoding(decoding, ASN1_ERR_LARGE);
		if (!*count) {
			numbers[(*count)++] = first_of(number);
			number -= numbers[0] * 40;
		}
		numbers[(*count)++] = (ASN1uint32_t)number;
	}
	decoding->pos += value->length;
	return TRUE;
}

int ASN1 ASN1BERDecObjectIdentifier2(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1objectidentifier2_t *value)
{
	content found;
	ASN1uint32_t numbers[ARRAYSIZE(value->value)], count;
	if (!take_plain(decoding, tag, &found) || !take_dotted(decoding, &found, numbers, ARRAYSIZE(numbers), &count))
		return FALSE;
	value->count = (ASN1uint16_t)count;
	CopyMemory(value->value, numbers, count * sizeof *numbers);
	return TRUE;
}

/* The whole list is one block, that is released by its first member. */
int ASN1 ASN1BERDecObjectIdentifier(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1objectidentifier_t *value)
{
	content found;
	ASN1uint32_t count;
	if (!take_plain(decoding, tag, &found))
		return FALSE;
	const ASN1uint32_t room = found.length + 1;
	if (room > MAXDWORD / sizeof(struct ASN1objectidentifier_s))
		return refuse_decoding(decoding, ASN1_ERR_LARGE);
	ASN1uint32_t *const numbers = take_memory(room * sizeof *numbers);
	if (!numbers)
		return refuse_decoding(decoding, ASN1_ERR_MEMORY);
	BOOL fine = take_dotted(decoding, &found, numbers, room, &count);
	if (fine) {
		count += !count;
		struct ASN1objectidentifier_s *const list = ASN1DecAlloc(decoding, count * sizeof *list);
		fine = list != NULL;
		for (ASN1uint32_t index = 0; fine && index < count; ++index)
			list[index] = (struct ASN1objectidentifier_s){index + 1 < count ? &list[index + 1] : NULL, numbers[index]};
		if (fine)
			*value = list;
	}
	drop_memory(numbers);
	return fine;
}

int ASN1 ASN1BERDecEoid(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1encodedOID_t *value)
{
	content found;
	ASN1octet_t *copy = NULL;
	if (!take_plain(decoding, tag, &found))
		return FALSE;
	if (found.length > MAXWORD)
		return refuse_decoding(decoding, ASN1_ERR_LARGE);
	if (found.length && !(copy = ASN1DecAlloc(decoding, found.length)))
		return FALSE;
	CopyMemory(copy, found.at, found.length);
	value->length = (ASN1uint16_t)found.length;
	value->value = copy;
	decoding->pos += found.length;
	return TRUE;
}

int ASN1 ASN1BEREoid2DotVal(ASN1decoding_t decoding, ASN1encodedOID_t *value, char **made)
{
	const ASN1octet_t *at = value->value, *const end = at + value->length;
	*made = NULL;
	if (!value->length)
		return FALSE;
	/* A byte is three digits at most, and the first may be two numbers. */
	char *const text = ASN1DecAlloc(decoding, value->length * 4 + 4);
	if (!text)
		return FALSE;
	for (int size = 0; at < end;) {
		ULONGLONG number;
		const ASN1error_e error = take_sevens(&at, end, MAXULONGLONG, &number);
		if (error) {
			ASN1_FreeDecoded(decoding, text, ASN1DECFREE_NON_PDU_ID);
			return refuse_decoding(decoding, error);
		}
		if (!size) {
			size += wsprintfA(text, "%u", first_of(number));
			number -= first_of(number) * 40;
		}
		size += wsprintfA(text + size, ".%I64u", number);
	}
	*made = text;
	return TRUE;
}

/* The digits of a time as they stand; nobody checks that the time exists. */
typedef struct {
	const char *at, *end;
} clock_text;

static unsigned take_two(clock_text *text)
{
	if (text->end - text->at < 2) {
		text->at = text->end;
		return 0;
	}
	text->at += 2;
	return (unsigned)(text->at[-2] - '0') * 10 + (unsigned)(text->at[-1] - '0');
}

static BOOL more_digits(const clock_text *text)
{
	return text->at < text->end && *text->at >= '0' && *text->at <= '9';
}

static void take_zone(clock_text *text, ASN1bool_t *universal, ASN1int16_t *minutes)
{
	*universal = FALSE;
	*minutes = 0;
	if (text->at == text->end)
		return;
	const char sign = *text->at++;
	*universal = sign == 'Z';
	if (sign == '+' || sign == '-') {
		int size = (int)take_two(text) * 60;
		size += (int)take_two(text);
		*minutes = (ASN1int16_t)(sign == '-' ? -size : size);
	}
}

static BOOL take_clock(ASN1decoding_t decoding, ASN1uint32_t tag, joined *whole, clock_text *text)
{
	if (!take_text(decoding, tag, whole))
		return FALSE;
	*text = (clock_text){(const char *)whole->bytes, (const char *)whole->bytes + whole->length};
	if (whole->length >= 10)
		return TRUE;
	ASN1_FreeDecoded(decoding, whole->bytes, ASN1DECFREE_NON_PDU_ID);
	return refuse_decoding(decoding, ASN1_ERR_CORRUPT);
}

int ASN1 ASN1BERDecGeneralizedTime(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1generalizedtime_t *value)
{
	joined whole = {.unit = OCTETS};
	clock_text text;
	if (!take_clock(decoding, tag, &whole, &text))
		return FALSE;
	const unsigned century = take_two(&text);
	value->year = (ASN1uint16_t)(century * 100 + take_two(&text));
	value->month = (ASN1uint8_t)take_two(&text);
	value->day = (ASN1uint8_t)take_two(&text);
	value->hour = (ASN1uint8_t)take_two(&text);
	value->minute = more_digits(&text) ? (ASN1uint8_t)take_two(&text) : 0;
	value->second = more_digits(&text) ? (ASN1uint8_t)take_two(&text) : 0;
	value->millisecond = 0;
	if (text.at < text.end && (*text.at == '.' || *text.at == ',')) {
		unsigned worth = 100;
		for (++text.at; more_digits(&text); ++text.at, worth /= 10)
			value->millisecond += (ASN1uint16_t)((*text.at - '0') * worth);
	}
	take_zone(&text, &value->universal, &value->diff);
	ASN1_FreeDecoded(decoding, whole.bytes, ASN1DECFREE_NON_PDU_ID);
	return TRUE;
}

int ASN1 ASN1BERDecUTCTime(ASN1decoding_t decoding, ASN1uint32_t tag, ASN1utctime_t *value)
{
	joined whole = {.unit = OCTETS};
	clock_text text;
	if (!take_clock(decoding, tag, &whole, &text))
		return FALSE;
	value->year = (ASN1uint8_t)take_two(&text);
	value->month = (ASN1uint8_t)take_two(&text);
	value->day = (ASN1uint8_t)take_two(&text);
	value->hour = (ASN1uint8_t)take_two(&text);
	value->minute = (ASN1uint8_t)take_two(&text);
	value->second = more_digits(&text) ? (ASN1uint8_t)take_two(&text) : 0;
	take_zone(&text, &value->universal, &value->diff);
	ASN1_FreeDecoded(decoding, whole.bytes, ASN1DECFREE_NON_PDU_ID);
	return TRUE;
}
