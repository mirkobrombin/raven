/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dbghelp.h"

/* Program databases: a file of streams in blocks. The stream of debug information names the others: the symbols the linker published and,
 * for each object file, its functions and data and the source lines they come from. */

typedef struct database {
	const BYTE *view;
	DWORD size, block, streams;
	/* The list of streams: how many, the size of each, and then the blocks of each. */
	const DWORD *directory;
	DWORD directory_words;
	block *memory;
} database;

typedef struct stream {
	const BYTE *bytes;
	DWORD size;
} stream;

enum { INFORMATION = 1, DEBUG_INFORMATION = 3 };
enum { PUBLIC = 0x110e, GLOBAL_FUNCTION = 0x1110, LOCAL_FUNCTION = 0x110f, GLOBAL_FUNCTION_ID = 0x1147, LOCAL_FUNCTION_ID = 0x1146, GLOBAL_DATA = 0x110d,
	LOCAL_DATA = 0x110c };
enum { LINES = 0xf2, FILES = 0xf4 };

static DWORD word_at(const BYTE *at)
{
	DWORD value;
	memcpy(&value, at, 4);
	return value;
}

/* The bytes of a type that needs no description of its own: below 0x1000 the kind is in the low byte, and a pointer to it above that. */
static DWORD plain_size(DWORD type)
{
	const DWORD pointer = type >> 8 & 15;
	if (type >= 0x1000)
		return 0;
	if (pointer)
		return pointer == 6 ? 8 : pointer == 7 ? 16 : 4;
	switch (type) {
	case 0x10: case 0x20: case 0x30: case 0x68: case 0x69: case 0x70: case 0x7c: return 1;
	case 0x11: case 0x21: case 0x31: case 0x71: case 0x72: case 0x73: case 0x7a: return 2;
	case 0x08: case 0x12: case 0x22: case 0x32: case 0x40: case 0x74: case 0x75: case 0x7b: return 4;
	case 0x13: case 0x23: case 0x33: case 0x41: case 0x76: case 0x77: return 8;
	case 0x42: return 10;
	case 0x14: case 0x24: case 0x78: case 0x79: return 16;
	default: return 0;
	}
}

static WORD half_at(const BYTE *at) { return (WORD)(at[0] | at[1] << 8); }

/* Blocks put after each other. */
static BYTE *gathered(database *from, const DWORD *blocks, DWORD size)
{
	BYTE *bytes = keep(&from->memory, (size_t)size + 8);
	for (DWORD done = 0; bytes && done < size; done += from->block, ++blocks) {
		const ULONGLONG at = (ULONGLONG)*blocks * from->block;
		const DWORD part = size - done < from->block ? size - done : from->block;
		if (at + part > from->size)
			return NULL;
		memcpy(bytes + done, from->view + at, part);
	}
	return bytes;
}

static BOOL open_database(database *from)
{
	static const char magic[] = "Microsoft C/C++ MSF 7.00\r\n\032DS";
	if (from->size < 56 || memcmp(from->view, magic, sizeof magic - 1))
		return FALSE;
	from->block = word_at(from->view + 32);
	const DWORD size = word_at(from->view + 44), map = word_at(from->view + 52);
	if (from->block < 512 || from->block > 65536 || size < 4 || size > from->size)
		return FALSE;
	const DWORD count = (size + from->block - 1) / from->block;
	if (((ULONGLONG)map + 1) * from->block > from->size || count * 4ULL > from->block)
		return FALSE;
	from->directory = (const DWORD *)gathered(from, (const DWORD *)(from->view + (size_t)map * from->block), size);
	from->directory_words = size / 4;
	from->streams = from->directory ? from->directory[0] : 0;
	return from->directory && from->streams < from->directory_words;
}
