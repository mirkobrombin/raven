/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven itss component: the format of compiled help files. A directory lists names with their places in one of two sections: one as it is, and one
 * compressed with LZX, which starts afresh every few frames so that a page can be reached without all that lies before it. */
#include "chm.h"
#include "../raven-cabinet/format.h"

enum { FRAME = 0x8000, SMALLEST_HEADER = 0x58, DIRECTORY_HEADER = 0x54, LARGEST_CHUNK = 0x100000, LONGEST_NAME = 0x1000 };

struct chm {
	LONG references;
	CRITICAL_SECTION lock;
	HANDLE file;
	ILockBytes *bytes;
	FILETIME time;
	ULONGLONG data;
	entry *entries;
	int count, room;
	/* The compressed section: its place, how much it holds, and the places of its frames. */
	BOOL packed;
	ULONGLONG packed_at, packed_size, plain_size;
	ULONGLONG *frames;
	DWORD frame_count, interval;
	unsigned window_bits;
	struct lzx_decoder *decoder;
	/* The frame that the decoder goes on with, and the one it left in `plain`. */
	DWORD next_frame, held_frame;
	BYTE plain[FRAME], input[FRAME + 6144];
};

static void *take(size_t size, void *context) { return allocate(size); }
static void give(void *block, void *context) { release_memory(block); }

static ULONGLONG get_64(const BYTE *at) { return get_32(at) | (ULONGLONG)get_32(at + 4) << 32; }

static BOOL read_at(HANDLE file, ILockBytes *bytes, ULONGLONG place, void *out, ULONG size)
{
	ULARGE_INTEGER at = {.QuadPart = place};
	DWORD got = 0;
	if (bytes)
		return SUCCEEDED(ILockBytes_ReadAt(bytes, at, out, size, &got)) && got == size;
	{
		OVERLAPPED from = {.Offset = at.LowPart, .OffsetHigh = at.HighPart};
		return ReadFile(file, out, size, &got, &from) && got == size;
	}
}

/* Numbers of seven bits a byte, the highest first. */
static BOOL take_number(const BYTE **at, const BYTE *end, ULONGLONG *out)
{
	int count;
	for (*out = 0, count = 0; *at < end && count < 9; ++count) {
		const BYTE one = *(*at)++;
		*out = *out << 7 | (one & 0x7f);
		if (!(one & 0x80))
			return TRUE;
	}
	return FALSE;
}

static HRESULT add_entries(chm *self, const BYTE *chunk, DWORD size)
{
	const DWORD unused = get_32(chunk + 4);
	const BYTE *at = chunk + 0x14, *const end = chunk + size - min(unused, size);
	while (at < end) {
		ULONGLONG length, section, offset, bytes;
		entry *into;
		int letters;
		if (!take_number(&at, end, &length) || !length || length > LONGEST_NAME || length > (ULONGLONG)(end - at))
			return STG_E_DOCFILECORRUPT;
		if (self->count == self->room) {
			const int room = self->room * 2 + 256;
			entry *const grown = allocate(room * sizeof *grown);
			if (!grown)
				return E_OUTOFMEMORY;
			CopyMemory(grown, self->entries, self->count * sizeof *grown);
			release_memory(self->entries);
			self->entries = grown;
			self->room = room;
		}
		into = self->entries + self->count;
		letters = MultiByteToWideChar(CP_UTF8, 0, (const char *)at, (int)length, NULL, 0);
		if (!(into->name = allocate((letters + 1) * sizeof(WCHAR))))
			return E_OUTOFMEMORY;
		++self->count;
		MultiByteToWideChar(CP_UTF8, 0, (const char *)at, (int)length, into->name, letters);
		at += length;
		if (!take_number(&at, end, &section) || !take_number(&at, end, &offset) || !take_number(&at, end, &bytes))
			return STG_E_DOCFILECORRUPT;
		into->section = (int)min(section, 0x7fffffff);
		into->offset = offset;
		into->size = bytes;
	}
	return S_OK;
}
