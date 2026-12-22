/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: the digests it lends to other system libraries, MD4 and MD5 (RFC 1320, 1321) and SHA-1 (FIPS 180-4), with the
 * contexts laid out as Windows has them. */
#include "ntdll_private.h"

typedef struct {
	ULONG bits[2], state[4];
	BYTE pending[64], digest[16];
} MD_CONTEXT;

typedef struct {
	ULONG unused[6], state[5], count[2];
	BYTE pending[64];
} SHA_CONTEXT;

static ULONG rotate(ULONG value, int count)
{
	return value << count | value >> (32 - count);
}

static void md4_block(ULONG *state, const BYTE *block)
{
	static const BYTE shifts[3][4] = {{3, 7, 11, 19}, {3, 5, 9, 13}, {3, 9, 11, 15}};
	static const BYTE order[16] = {0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15};
	ULONG x[16], a = state[0], b = state[1], c = state[2], d = state[3];
	CopyMemory(x, block, sizeof x);
	for (int step = 0; step < 48; ++step) {
		const int round = step / 16, index = step % 16;
		const ULONG mixed = round == 0 ? (b & c) | (~b & d) : round == 1 ? (b & c) | (b & d) | (c & d) : b ^ c ^ d;
		const int word = round == 0 ? index : round == 1 ? index / 4 + index % 4 * 4 : order[index];
		const ULONG next = rotate(a + mixed + x[word] + (round == 0 ? 0 : round == 1 ? 0x5a827999U : 0x6ed9eba1U), shifts[round][index % 4]);
		a = d;
		d = c;
		c = b;
		b = next;
	}
	state[0] += a;
	state[1] += b;
	state[2] += c;
	state[3] += d;
}

static void md5_block(ULONG *state, const BYTE *block)
{
	/* The whole part of 2^32 times the absolute sine of each step. */
	static const ULONG sines[64] = {0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af,
		0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453,
		0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681,
		0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5,
		0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0,
		0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
	static const BYTE shifts[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
	ULONG x[16], a = state[0], b = state[1], c = state[2], d = state[3];
	CopyMemory(x, block, sizeof x);
	for (int step = 0; step < 64; ++step) {
		const int round = step / 16;
		const ULONG mixed = round == 0 ? (b & c) | (~b & d) : round == 1 ? (b & d) | (c & ~d) : round == 2 ? b ^ c ^ d : c ^ (b | ~d);
		const int word = (round == 0 ? step : round == 1 ? 5 * step + 1 : round == 2 ? 3 * step + 5 : 7 * step) & 15;
		const ULONG next = b + rotate(a + mixed + x[word] + sines[step], shifts[round][step % 4]);
		a = d;
		d = c;
		c = b;
		b = next;
	}
	state[0] += a;
	state[1] += b;
	state[2] += c;
	state[3] += d;
}

static void sha_block(ULONG *state, const BYTE *block)
{
	ULONG w[80], a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
	for (int index = 0; index < 16; ++index)
		w[index] = (ULONG)block[index * 4] << 24 | (ULONG)block[index * 4 + 1] << 16 | (ULONG)block[index * 4 + 2] << 8 | block[index * 4 + 3];
	for (int index = 16; index < 80; ++index)
		w[index] = rotate(w[index - 3] ^ w[index - 8] ^ w[index - 14] ^ w[index - 16], 1);
	for (int step = 0; step < 80; ++step) {
		const ULONG mixed = step < 20 ? ((b & c) | (~b & d)) + 0x5a827999U : step < 40 ? (b ^ c ^ d) + 0x6ed9eba1U :
			step < 60 ? ((b & c) | (b & d) | (c & d)) + 0x8f1bbcdcU : (b ^ c ^ d) + 0xca62c1d6U;
		const ULONG next = rotate(a, 5) + mixed + e + w[step];
		e = d;
		d = c;
		c = rotate(b, 30);
		b = a;
		a = next;
	}
	state[0] += a;
	state[1] += b;
	state[2] += c;
	state[3] += d;
	state[4] += e;
}

typedef void (*block_routine)(ULONG *state, const BYTE *block);

/* Takes `length` more bytes after the `held` ones already waiting for a block. */
static void feed(block_routine block, ULONG *state, BYTE *pending, ULONG held, const BYTE *data, ULONG length)
{
	while (length) {
		const ULONG part = min(64 - held, length);
		CopyMemory(pending + held, data, part);
		data += part;
		length -= part;
		if ((held += part) == 64) {
			block(state, pending);
			held = 0;
		}
	}
}

static void md_init(MD_CONTEXT *context)
{
	static const ULONG start[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
	ZeroMemory(context, sizeof *context);
	CopyMemory(context->state, start, sizeof start);
}

static void md_update(block_routine block, MD_CONTEXT *context, const BYTE *data, ULONG length)
{
	const ULONG held = context->bits[0] >> 3 & 63;
	const ULONGLONG bits = (context->bits[0] | (ULONGLONG)context->bits[1] << 32) + ((ULONGLONG)length << 3);
	context->bits[0] = (ULONG)bits;
	context->bits[1] = (ULONG)(bits >> 32);
	feed(block, context->state, context->pending, held, data, length);
}

static void md_final(block_routine block, MD_CONTEXT *context)
{
	static const BYTE padding[64] = {0x80};
	const ULONG bits[2] = {context->bits[0], context->bits[1]}, held = bits[0] >> 3 & 63;
	md_update(block, context, padding, held < 56 ? 56 - held : 120 - held);
	md_update(block, context, (const BYTE *)bits, sizeof bits);
	CopyMemory(context->digest, context->state, sizeof context->digest);
}

NATIVE(void) MD4Init(MD_CONTEXT *context) { md_init(context); }
NATIVE(void) MD4Update(MD_CONTEXT *context, const BYTE *data, ULONG length) { md_update(md4_block, context, data, length); }
NATIVE(void) MD4Final(MD_CONTEXT *context) { md_final(md4_block, context); }
NATIVE(void) MD5Init(MD_CONTEXT *context) { md_init(context); }
NATIVE(void) MD5Update(MD_CONTEXT *context, const BYTE *data, ULONG length) { md_update(md5_block, context, data, length); }
NATIVE(void) MD5Final(MD_CONTEXT *context) { md_final(md5_block, context); }

NATIVE(void) A_SHAInit(SHA_CONTEXT *context)
{
	static const ULONG start[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
	ZeroMemory(context, sizeof *context);
	CopyMemory(context->state, start, sizeof start);
}

/* The count is of bytes, its higher word first. */
NATIVE(void) A_SHAUpdate(SHA_CONTEXT *context, const BYTE *data, ULONG length)
{
	const ULONG held = context->count[1] & 63;
	const ULONGLONG count = ((ULONGLONG)context->count[0] << 32 | context->count[1]) + length;
	context->count[0] = (ULONG)(count >> 32);
	context->count[1] = (ULONG)count;
	feed(sha_block, context->state, context->pending, held, data, length);
}

NATIVE(void) A_SHAFinal(SHA_CONTEXT *context, ULONG *digest)
{
	static const BYTE padding[64] = {0x80};
	const ULONGLONG bits = ((ULONGLONG)context->count[0] << 32 | context->count[1]) << 3;
	const ULONG held = context->count[1] & 63;
	BYTE size[8];
	for (int index = 0; index < 8; ++index)
		size[index] = (BYTE)(bits >> (56 - index * 8));
	A_SHAUpdate(context, padding, held < 56 ? 56 - held : 120 - held);
	A_SHAUpdate(context, size, sizeof size);
	for (int index = 0; index < 5; ++index)
		digest[index] = __builtin_bswap32(context->state[index]);
	A_SHAInit(context);
}

/* A service's identifier: S-1-5-80 and the five words of the SHA-1 of its name in upper case. */
NATIVE(NTSTATUS) RtlCreateServiceSid(const UNICODE_STRING *name, PSID sid, ULONG *size)
{
	const ULONG needed = offsetof(SID, SubAuthority) + 6 * sizeof(ULONG);
	SHA_CONTEXT context;
	if (*size < needed) {
		*size = needed;
		return STATUS_BUFFER_TOO_SMALL;
	}
	SID *self = sid;
	*size = needed;
	*self = (SID){SID_REVISION, 6, {SECURITY_NT_AUTHORITY}, {SECURITY_SERVICE_ID_BASE_RID}};
	A_SHAInit(&context);
	for (USHORT index = 0; index < name->Length / sizeof(WCHAR); ++index) {
		const WCHAR character = upper_character(name->Buffer[index]);
		A_SHAUpdate(&context, (const BYTE *)&character, sizeof character);
	}
	A_SHAFinal(&context, &self->SubAuthority[1]);
	return STATUS_SUCCESS;
}
