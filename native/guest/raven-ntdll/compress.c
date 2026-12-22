/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: LZNT1, the compression of NTFS and of the packers that borrow it from the system.
 *
 * The data is cut into chunks of 4096 bytes, each with a word before it: twelve bits of size less one, the signature 3 and a mark for a
 * chunk that is compressed. A compressed chunk is groups of a flag byte and eight items, a byte as it is or a word that copies from
 * before; the further into the chunk, the more bits of that word are the distance and the fewer the length. */
#include "ntdll_private.h"

#define FORMAT_DEFAULT 1
#define FORMAT_LZNT1 2
#define CHUNK 4096
#define CHUNK_PACKED 0x8000
#define CHUNK_SIGNATURE 0x3000

static NTSTATUS check_format(USHORT format)
{
	format &= 0xff;
	return !format || format == FORMAT_DEFAULT ? STATUS_INVALID_PARAMETER : format == FORMAT_LZNT1 ? STATUS_SUCCESS : STATUS_UNSUPPORTED_COMPRESSION;
}

/* The bits of a copy's length once `position` bytes of the chunk are there. */
static int length_bits(ULONG position)
{
	int bits = 12;
	for (ULONG limit = 16; position > limit && bits > 4; limit <<= 1)
		--bits;
	return bits;
}

static BOOL unpack_chunk(const BYTE *in, const BYTE *end, BYTE *out, ULONG room, ULONG *count)
{
	ULONG at = 0;
	while (in < end && at < room) {
		BYTE flags = *in++;
		for (int item = 0; item < 8 && in < end && at < room; ++item, flags >>= 1) {
			if (!(flags & 1)) {
				out[at++] = *in++;
				continue;
			}
			if (in + 1 >= end || !at)
				return FALSE;
			const USHORT word = (USHORT)(in[0] | in[1] << 8);
			const int bits = length_bits(at);
			const ULONG distance = (word >> bits) + 1U;
			ULONG length = (word & ((1U << bits) - 1)) + 3;
			in += 2;
			if (distance > at)
				return FALSE;
			for (; length && at < room; --length, ++at)
				out[at] = out[at - distance];
		}
	}
	*count = at;
	return TRUE;
}
