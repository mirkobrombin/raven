/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "message.h"

/* Lays a structure out in the caller's memory with what it points to behind it. The first pass has no memory and only counts. */
struct packer {
	BYTE *base;
	DWORD at;
};

typedef BOOL (*pack_function)(struct packer *to, const void *from);

BOOL give_bytes(void *out, DWORD *size, const void *data, DWORD count)
{
	const DWORD room = *size;

	*size = count;
	if (!out)
		return TRUE;
	if (room < count) {
		SetLastError(ERROR_MORE_DATA);
		return FALSE;
	}
	if (count)
		CopyMemory(out, data, count);
	return TRUE;
}

static BOOL give_number(void *out, DWORD *size, DWORD value)
{
	return give_bytes(out, size, &value, sizeof value);
}

static BOOL give_packed(void *out, DWORD *size, pack_function pack, const void *from)
{
	struct packer to = {NULL, 0};
	const DWORD room = *size;

	if (!pack(&to, from))
		return FALSE;
	*size = to.at;
	if (!out)
		return TRUE;
	if (room < to.at) {
		SetLastError(ERROR_MORE_DATA);
		return FALSE;
	}
	ZeroMemory(out, to.at);
	to.base = out;
	to.at = 0;
	return pack(&to, from);
}

static void *reserve(struct packer *to, DWORD size)
{
	void *place;

	to->at = (to->at + sizeof(void *) - 1) & ~(DWORD)(sizeof(void *) - 1);
	place = to->base ? to->base + to->at : NULL;
	to->at += size;
	return place;
}

static void pack_blob(struct packer *to, CRYPT_DATA_BLOB *out, struct span from)
{
	BYTE *bytes = reserve(to, from.size);

	if (!bytes)
		return;
	out->cbData = from.size;
	out->pbData = from.size ? bytes : NULL;
	if (from.size)
		CopyMemory(bytes, from.data, from.size);
}

/* An integer in the byte order the structures use, the last byte first. */
static void pack_integer(struct packer *to, CRYPT_INTEGER_BLOB *out, struct span from)
{
	BYTE *bytes = reserve(to, from.size);
	DWORD at;

	if (!bytes)
		return;
	out->cbData = from.size;
	out->pbData = bytes;
	for (at = 0; at < from.size; ++at)
		bytes[at] = from.data[from.size - 1 - at];
}
