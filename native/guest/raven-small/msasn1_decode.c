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
