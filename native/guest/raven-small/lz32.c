/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven lz32 component: files packed one by one with COMPRESS, as old setups ship them, read as if they were plain. The handle of a plain file is its
 * own file handle; that of a packed one is a small number above LZ_FIRST. */
#include <windows.h>
#include <lzexpand.h>

#define EXPORT __declspec(dllexport)

enum { LZ_FIRST = 0x400, LZ_FILES = 64, WINDOW = 4096, BLOCK = 2048 };
enum { PACKED_PLAIN, PACKED_TURNED, PACKED_WINDOW };

typedef struct {
	HANDLE file;
	int method;
	DWORD start, size;
	LONG place;
	/* What the unpacking has come to: the bytes of the last window, the flags of the next items and a copy that is under way. */
	DWORD done;
	BYTE window[WINDOW], block[BLOCK];
	DWORD at, flags, copy_from, copy_left, block_at, block_size;
} packed;

static packed *files[LZ_FILES];
static SRWLOCK lock = SRWLOCK_INIT;

static packed *packed_of(INT handle)
{
	return handle >= LZ_FIRST && handle < LZ_FIRST + LZ_FILES ? files[handle - LZ_FIRST] : NULL;
}

static BOOL read_byte(packed *self, BYTE *out)
{
	if (self->block_at == self->block_size) {
		self->block_at = 0;
		if (!ReadFile(self->file, self->block, BLOCK, &self->block_size, NULL) || !self->block_size) {
			self->block_size = 0;
			return FALSE;
		}
	}
	*out = self->block[self->block_at++];
	return TRUE;
}

static BOOL rewind(packed *self)
{
	int index;
	for (index = 0; index < WINDOW; ++index)
		self->window[index] = ' ';
	self->at = WINDOW - 16;
	self->done = self->flags = self->copy_left = self->block_at = self->block_size = 0;
	return SetFilePointer(self->file, (LONG)self->start, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER;
}

/* The next byte of the file as it was. Eight items share a byte of flags: a set one is a byte, a clear one a place and a length in the window. */
static BOOL next_byte(packed *self, BYTE *out)
{
	BYTE first, second;
	if (self->method != PACKED_WINDOW) {
		if (!read_byte(self, out))
			return FALSE;
		if (self->method == PACKED_TURNED)
			*out ^= 0xff;
		++self->done;
		return TRUE;
	}
	if (!self->copy_left) {
		if (!(self->flags & 0x100)) {
			if (!read_byte(self, &first))
				return FALSE;
			self->flags = first | 0xff00;
		}
		if (self->flags & 1) {
			if (!read_byte(self, &first))
				return FALSE;
			self->flags >>= 1;
			*out = self->window[self->at] = first;
			self->at = (self->at + 1) % WINDOW;
			++self->done;
			return TRUE;
		}
		if (!read_byte(self, &first) || !read_byte(self, &second))
			return FALSE;
		self->flags >>= 1;
		self->copy_from = first | (second & 0xf0) << 4;
		self->copy_left = (second & 15) + 3;
	}
	*out = self->window[self->at] = self->window[self->copy_from];
	self->at = (self->at + 1) % WINDOW;
	self->copy_from = (self->copy_from + 1) % WINDOW;
	--self->copy_left;
	++self->done;
	return TRUE;
}
