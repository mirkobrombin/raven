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
