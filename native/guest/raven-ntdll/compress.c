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

/* The bytes from `skip` on; a chunk shorter than the others leaves zeroes behind it when more follow. */
static NTSTATUS unpack(BYTE *out, ULONG room, const BYTE *in, ULONG length, ULONG skip, ULONG *final)
{
	const BYTE *const end = in + length;
	ULONG written = 0;
	BYTE *whole = NULL;
	NTSTATUS status = STATUS_SUCCESS;
	while (in + sizeof(USHORT) <= end && written < room) {
		const USHORT header = (USHORT)(in[0] | in[1] << 8);
		const ULONG size = (header & 0xfff) + 1U;
		if (!header)
			break;
		in += sizeof(USHORT);
		if ((ULONG)(end - in) < size) {
			status = STATUS_BAD_COMPRESSION_BUFFER;
			break;
		}
		const BYTE *const data = in;
		in += size;
		if (skip >= CHUNK) {
			skip -= CHUNK;
			continue;
		}
		if (!whole && !(whole = allocate(CHUNK))) {
			status = STATUS_NO_MEMORY;
			break;
		}
		ULONG count = min(size, CHUNK);
		if (!(header & CHUNK_PACKED)) {
			CopyMemory(whole, data, count);
		} else if (!unpack_chunk(data, data + size, whole, CHUNK, &count)) {
			status = STATUS_BAD_COMPRESSION_BUFFER;
			break;
		}
		if (count < CHUNK && in + sizeof(USHORT) <= end && (in[0] | in[1])) {
			ZeroMemory(whole + count, CHUNK - count);
			count = CHUNK;
		}
		if (count > skip) {
			const ULONG part = min(count - skip, room - written);
			CopyMemory(out + written, whole + skip, part);
			written += part;
		}
		skip = 0;
	}
	release(whole);
	if (final)
		*final = written;
	return status;
}

NATIVE(NTSTATUS) RtlDecompressFragment(USHORT format, BYTE *out, ULONG room, const BYTE *in, ULONG length, ULONG offset, ULONG *final, void *workspace)
{
	const NTSTATUS status = check_format(format);
	return NT_SUCCESS(status) ? unpack(out, room, in, length, offset, final) : status;
}

NATIVE(NTSTATUS) RtlDecompressBuffer(USHORT format, BYTE *out, ULONG room, const BYTE *in, ULONG length, ULONG *final)
{
	return RtlDecompressFragment(format, out, room, in, length, 0, final, NULL);
}

/* The workspace: where each group of three bytes was last seen in the chunk, one more than its place. */
#define SLOTS 4096

static ULONG slot_of(const BYTE *at)
{
	return ((at[0] | at[1] << 8 | (ULONG)at[2] << 16) * 0x9e3779b1U) >> 20;
}

/* One chunk packed into `out`, which has room for a whole one; its size, or 0 when it would not get smaller. */
static ULONG pack_chunk(const BYTE *in, ULONG length, BYTE *out, USHORT *seen)
{
	ULONG at = 0, used = 0, flags = 0;
	int item = 8;
	ZeroMemory(seen, SLOTS * sizeof *seen);
	while (at < length) {
		if (item == 8) {
			if (used >= length)
				return 0;
			flags = used++;
			out[flags] = 0;
			item = 0;
		}
		ULONG best = 0, from = 0;
		if (at + 3 <= length) {
			USHORT *const slot = &seen[slot_of(in + at)];
			const int bits = length_bits(at);
			if (*slot && at - (*slot - 1U) <= 1U << (16 - bits)) {
				const ULONG most = min(length - at, (1U << bits) + 2);
				from = *slot - 1U;
				while (best < most && in[from + best] == in[at + best])
					++best;
			}
			if (best >= 3) {
				if (used + 2 >= length)
					return 0;
				const USHORT word = (USHORT)((at - from - 1) << bits | (best - 3));
				out[used++] = (BYTE)word;
				out[used++] = (BYTE)(word >> 8);
				out[flags] |= (BYTE)(1 << item);
			}
			*slot = (USHORT)(at + 1);
		}
		if (best < 3) {
			if (used + 1 >= length)
				return 0;
			out[used++] = in[at++];
		} else {
			at += best;
		}
		++item;
	}
	return used;
}

NATIVE(NTSTATUS) RtlCompressBuffer(USHORT format, const BYTE *in, ULONG length, BYTE *out, ULONG room, ULONG chunk, ULONG *final, void *workspace)
{
	const NTSTATUS status = check_format(format);
	ULONG written = 0;
	if (!NT_SUCCESS(status))
		return status;
	BYTE *packed = allocate(CHUNK);
	if (!packed)
		return STATUS_NO_MEMORY;
	while (length) {
		const ULONG size = min(length, CHUNK), small = pack_chunk(in, size, packed, workspace), stored = small ? small : size;
		if (written + sizeof(USHORT) + stored > room) {
			release(packed);
			return STATUS_BUFFER_TOO_SMALL;
		}
		const USHORT header = (USHORT)(CHUNK_SIGNATURE | (small ? CHUNK_PACKED : 0) | (stored - 1));
		out[written++] = (BYTE)header;
		out[written++] = (BYTE)(header >> 8);
		CopyMemory(out + written, small ? packed : in, stored);
		written += stored;
		in += size;
		length -= size;
	}
	release(packed);
	*final = written;
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlGetCompressionWorkSpaceSize(USHORT format, ULONG *whole, ULONG *fragment)
{
	const NTSTATUS status = check_format(format);
	if (NT_SUCCESS(status)) {
		*whole = SLOTS * sizeof(USHORT);
		*fragment = CHUNK;
	}
	return status;
}
