/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Certificate trust lists: reading and writing them, what a context tells, the stores that hold them and what is found in them. */
#include <windows.h>
#include <wincrypt.h>
#include "trust_lists_certificate.h"
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "trust_lists_answers.inc"
#endif

#define BOTH (X509_ASN_ENCODING | PKCS_7_ASN_ENCODING)
#define UNSET 0xdeadbeef

/* ---- the lists the calls are made with ---- */

typedef struct bytes {
	BYTE data[1 << 15];
	DWORD size;
} bytes;

static void put(bytes *to, const void *data, DWORD size)
{
	for (DWORD at = 0; at < size; ++at)
		to->data[to->size++] = ((const BYTE *)data)[at];
}

static void wrap(bytes *to, BYTE tag, const void *data, DWORD size)
{
	const BYTE head[4] = {tag, size > 255 ? 0x82 : size > 127 ? 0x81 : (BYTE)size, size > 255 ? (BYTE)(size >> 8) : (BYTE)size, (BYTE)size};
	put(to, head, size > 255 ? 4 : size > 127 ? 3 : 2);
	put(to, data, size);
}

static const BYTE usage_first[] = {0x06, 0x02, 0x2a, 0x03}, usage_second[] = {0x06, 0x03, 0x2a, 0x03, 0x04};
static const BYTE sha1_name[] = {0x30, 0x09, 0x06, 0x05, 0x2b, 0x0e, 0x03, 0x02, 0x1a, 0x05, 0x00};
static const BYTE md5_name[] = {0x30, 0x0c, 0x06, 0x08, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x02, 0x05, 0x05, 0x00};
static const BYTE list_name[] = {0x06, 0x09, 0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x0a, 0x01};
static const BYTE signed_name[] = {0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x02};
static const BYTE data_name[] = {0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x01};

typedef struct shape {
	int usages; /* 1: the first, 2: the second, 3: both */
	const char *name;
	int number;
	int year; /* of this update */
	BOOL ends, md5, extension;
	int entries; /* 0: none; otherwise the hash of the certificate is among them */
	BOOL longer; /* whether a subject has 32 bytes and not 20 */
} shape;

static BYTE certificate_hash[20];

static void entry_of(bytes *to, const BYTE *id, DWORD size, BOOL attribute)
{
	static const BYTE friendly[] = {0x30, 0x0a, 0x06, 0x03, 0x2a, 0x03, 0x05, 0x31, 0x03, 0x02, 0x01, 0x07};
	static bytes inside;
	inside.size = 0;
	wrap(&inside, 0x04, id, size);
	if (attribute)
		wrap(&inside, 0x31, friendly, sizeof friendly);
	wrap(to, 0x30, inside.data, inside.size);
}
