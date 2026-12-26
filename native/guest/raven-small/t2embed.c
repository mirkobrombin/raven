/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* t2embed.dll: TrueType fonts inside documents. A font is written behind a head that tells its names and what its owner allows, whole or
 * with some of its characters only, compressed or not, and used from there by the program that opened the document alone. */
#include "microtype.h"
#include <fontsub.h>

#define EXPORT __declspec(dllexport)

typedef ULONG(__cdecl *stream_call)(void *context, void *bytes, ULONG size);

/* What a document is bound to, or where it was opened from. */
typedef struct {
	USHORT size, length;
	const WCHAR *text;
} place_name;

enum {
	NO_DEVICE = 0x6, NO_MEMORY = 0x7, NO_REFERENCE = 0x8, NO_OUTLINES = 0xa, NO_CHARSET = 0x15, NO_FILE = 0x17, NOT_ALLOWED = 0x104, NOT_SUBSET = 0x106, NOT_READ = 0x107,
	NOT_WRITTEN = 0x108, NOT_INSTALLED = 0x111, NOT_DECOMPRESSED = 0x112, NO_FACE_NAME = 0x113, NO_STREAM = 0x114, NO_STATUS = 0x115, NO_PRIVATE_STATUS = 0x116, NO_KIND = 0x117,
	NO_ENABLED = 0x118, WRONG_PLACE = 0x11a
};

/* What the owner of a font allows: printing the document, changing it, and keeping the font. */
enum { FOR_PRINTING = 1, FOR_EDITING = 2, FOR_KEEPING = 3, FOR_NOTHING = 4 };
enum { RIGHT_NONE = 2, RIGHT_PRINTING = 4, RIGHT_EDITING = 8, RIGHT_WHOLE_ONLY = 0x100 };

enum { SOME_CHARACTERS = 1, COMPRESSED = 4, BOUND_TO_PLACE = 0x80, ENCRYPTED = 0x10000000 };
enum { STATUS_SUBSET = 1, STATUS_WHOLE_ONLY = 4, KEEP_FONT = 1 };
enum { CHARACTERS_UNICODE = 1, CHARACTERS_SYMBOL = 2, CHARACTERS_GLYPHS = 3 };

enum { DOCUMENT_MAGIC = 0x504c, VERSION_1 = 0x00010000, VERSION_2_1 = 0x00020001, VERSION_2_2 = 0x00020002, SUM_KEY = 0x50475342, DATA_KEY = 0x50 };

/* The head of an embedded font, up to its names: numbers with their lowest byte first. */
typedef struct {
	DWORD size, font_size, version, flags;
	BYTE panose[10], charset, italic;
	DWORD weight;
	WORD rights, magic;
	DWORD ranges[4], pages[2], adjustment, reserved[4];
} document_head;

typedef struct loaded_font {
	struct loaded_font *next;
	HANDLE held;
	WCHAR name[LF_FULLFACESIZE];
} loaded_font;

static SRWLOCK lock = SRWLOCK_INIT;
static loaded_font *fonts;

enum { NAME_FAMILY = 1, NAME_STYLE = 2, NAME_UNIQUE = 3, NAME_FULL = 4, NAME_VERSION = 5, NAME_TYPOGRAPHIC_FAMILY = 16, MACINTOSH_PLATFORM = 1, WINDOWS_PLATFORM = 3, ENGLISH = 0x409, NAME_HEAD = 6, NAME_RECORD = 12 };

/* ---- the names in a font ---- */

static BOOL name_at(const font_table *table, DWORD at, const BYTE **record, const BYTE **text)
{
	if (table->size < NAME_HEAD || at >= get16(table->bytes + 2) || NAME_HEAD + (at + 1) * NAME_RECORD > table->size)
		return FALSE;
	*record = table->bytes + NAME_HEAD + at * NAME_RECORD;
	const DWORD place = get16(table->bytes + 4) + get16(*record + 10);
	if (place > table->size || get16(*record + 8) > table->size - place)
		return FALSE;
	*text = table->bytes + place;
	return TRUE;
}

/* The name of a kind, in English when it is there. */
static void read_name(const font_table *table, DWORD kind, WCHAR *out, DWORD room)
{
	const BYTE *record, *text;
	BOOL english = FALSE;
	*out = 0;
	for (DWORD at = 0; name_at(table, at, &record, &text); ++at) {
		if (get16(record) != WINDOWS_PLATFORM || get16(record + 6) != kind || english)
			continue;
		english = get16(record + 4) == ENGLISH;
		if (*out && !english)
			continue;
		const DWORD count = min(get16(record + 8) / 2, room - 1);
		for (DWORD letter = 0; letter < count; ++letter)
			out[letter] = (WCHAR)get16(text + letter * 2);
		out[count] = 0;
	}
}
