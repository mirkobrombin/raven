/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#pragma once
#include <windows.h>
#define __CRT__NO_INLINE 1
/* The headers declare what programs import; here the same functions are the ones that go out. */
#define dllimport dllexport
#include <msasn1.h>
#include <msber.h>
#undef dllimport

#define ASN1 __declspec(dllexport) WINAPI

enum { FIRST_ROOM = 1024, CONSTRUCTED = 0x20, LONG_TAG = 0x1f, CLASSES = 0xc0000000 };

/* What a program sees of an encoder or decoder comes first; it writes to these fields itself. */
typedef struct encoder {
	struct ASN1encoding_s seen;
	struct encoder *parent;
} encoder;

typedef struct decoder {
	struct ASN1decoding_s seen;
	struct decoder *parent, *children, *next;
	/* Room of the program that takes the place of allocated memory. */
	ASN1octet_t *room;
	ASN1uint32_t room_size, room_used, room_needed;
	BOOL has_room;
} decoder;

/* Encoded bytes that lie in the message, with the decoder's place behind them. */
typedef struct {
	const ASN1octet_t *at;
	ASN1uint32_t length;
	BOOL constructed, endless;
} content;

void *take_memory(SIZE_T size);
void drop_memory(void *memory);
BOOL refuse_encoding(ASN1encoding_t encoding, ASN1error_e error);
BOOL refuse_decoding(ASN1decoding_t decoding, ASN1error_e error);
BOOL put_bytes(ASN1encoding_t encoding, const void *bytes, ASN1uint32_t count);
/* The header of a value and then its bytes, which the caller fills in. */
ASN1octet_t *put_value(ASN1encoding_t encoding, ASN1uint32_t tag, ASN1uint32_t length);
/* The content of the next value if it has this tag. */
BOOL take_value(ASN1decoding_t decoding, ASN1uint32_t tag, content *value);
