/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: the digest that signs packets, SHA-1 of FIPS 180. */
#include "line.h"
#include <wincrypt.h>

typedef struct {
	DWORD state[5], used;
	ULONGLONG bits;
	BYTE block[64];
} hash;

static DWORD turn(DWORD value, int by) { return value << by | value >> (32 - by); }

static void mix_block(hash *self)
{
	static const DWORD constants[4] = {0x5a827999, 0x6ed9eba1, 0x8f1bbcdc, 0xca62c1d6};
	DWORD words[80], a = self->state[0], b = self->state[1], c = self->state[2], d = self->state[3], e = self->state[4], next;
	int index;
	for (index = 0; index < 16; ++index)
		words[index] = (DWORD)self->block[4 * index] << 24 | self->block[4 * index + 1] << 16 | self->block[4 * index + 2] << 8 | self->block[4 * index + 3];
	for (; index < 80; ++index)
		words[index] = turn(words[index - 3] ^ words[index - 8] ^ words[index - 14] ^ words[index - 16], 1);
	for (index = 0; index < 80; ++index) {
		const DWORD chosen = index < 20 ? (b & c) | (~b & d) : index >= 40 && index < 60 ? (b & c) | (b & d) | (c & d) : b ^ c ^ d;
		next = turn(a, 5) + chosen + e + words[index] + constants[index / 20];
		e = d;
		d = c;
		c = turn(b, 30);
		b = a;
		a = next;
	}
	self->state[0] += a;
	self->state[1] += b;
	self->state[2] += c;
	self->state[3] += d;
	self->state[4] += e;
	self->used = 0;
}

static void add_bytes(hash *self, const BYTE *bytes, DWORD size)
{
	self->bits += (ULONGLONG)size * 8;
	while (size--) {
		self->block[self->used++] = *bytes++;
		if (self->used == sizeof self->block)
			mix_block(self);
	}
}

ULONGLONG digest(const void *first, DWORD first_size, const void *second, DWORD second_size)
{
	hash made = {{0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0}, 0, 0, {0}};
	static const BYTE one = 0x80, none;
	BYTE length[8], out[8];
	ULONGLONG result;
	int index;
	add_bytes(&made, first, first_size);
	add_bytes(&made, second, second_size);
	for (index = 0; index < 8; ++index)
		length[index] = (BYTE)(made.bits >> (56 - 8 * index));
	add_bytes(&made, &one, 1);
	while (made.used != 56)
		add_bytes(&made, &none, 1);
	add_bytes(&made, length, sizeof length);
	for (index = 0; index < 8; ++index)
		out[index] = (BYTE)(made.state[index / 4] >> (24 - 8 * (index % 4)));
	memcpy(&result, out, sizeof result);
	return result;
}

ULONGLONG random_secret(void)
{
	ULONGLONG made = 0;
	HCRYPTPROV provider;
	if (CryptAcquireContextW(&provider, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
		CryptGenRandom(provider, sizeof made, (BYTE *)&made);
		CryptReleaseContext(provider, 0);
	}
	/* Zero means that there is none. */
	return made ? made : GetTickCount() | 1;
}
