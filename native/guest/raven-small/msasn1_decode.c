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
