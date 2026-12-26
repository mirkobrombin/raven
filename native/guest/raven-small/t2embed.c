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

/* The names again, with another family, or without the ones a font with some characters does not need. */
static BOOL rewrite_names(const font_table *table, const WCHAR *family, BOOL fewer, byte_buffer *out)
{
	const BYTE *record, *text;
	byte_buffer texts = {0};
	DWORD count = 0;
	buffer_add(out, table->bytes, table->size < NAME_HEAD ? table->size : NAME_HEAD);
	for (; name_at(table, count, &record, &text); ++count) {
		const DWORD kind = get16(record + 6), place = texts.size;
		if (family && (kind == NAME_FAMILY || kind == NAME_TYPOGRAPHIC_FAMILY)) {
			for (const WCHAR *letter = family; *letter; ++letter) {
				if (get16(record) == MACINTOSH_PLATFORM)
					buffer_byte(&texts, *letter < 128 ? *letter : '?');
				else
					buffer_word(&texts, *letter);
			}
		} else if (!fewer || (kind != NAME_UNIQUE && kind != NAME_FULL)) {
			buffer_add(&texts, text, get16(record + 8));
		}
		buffer_add(out, record, 8);
		buffer_word(out, texts.size - place);
		buffer_word(out, place);
	}
	if (!out->failed && out->size >= NAME_HEAD) {
		put16(out->bytes + 2, count);
		put16(out->bytes + 4, NAME_HEAD + count * NAME_RECORD);
	}
	buffer_add(out, texts.bytes, texts.size);
	const BOOL made = !texts.failed && !out->failed && texts.size <= 0xffff;
	buffer_free(&texts);
	return made;
}

/* ---- what may be done with a font ---- */

static DWORD kind_of_rights(DWORD rights)
{
	return rights & RIGHT_EDITING ? FOR_EDITING : rights & RIGHT_PRINTING ? FOR_PRINTING : rights & RIGHT_NONE ? FOR_NOTHING : FOR_KEEPING;
}

static DWORD system_tag(char a, char b, char c, char d) { return (BYTE)a | (BYTE)b << 8 | (BYTE)c << 16 | (DWORD)(BYTE)d << 24; }

EXPORT LONG WINAPI TTGetEmbeddingType(HDC canvas, ULONG *kind)
{
	BYTE rights[2];
	if (!canvas)
		return NO_DEVICE;
	if (!kind)
		return NO_KIND;
	if (GetFontData(canvas, system_tag('O', 'S', '/', '2'), 8, rights, sizeof rights) != sizeof rights)
		return NO_OUTLINES;
	*kind = kind_of_rights(get16(rights));
	return 0;
}

/* The fonts somebody switched embedding off for are values of a key, by their names. */
static const WCHAR excluded[] = L"SOFTWARE\\Microsoft\\Shared Tools\\t2embed";

static BOOL is_excluded(const WCHAR *face)
{
	HKEY key;
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, excluded, 0, KEY_QUERY_VALUE, &key))
		return FALSE;
	const BOOL found = !RegQueryValueExW(key, face, NULL, NULL, NULL, NULL);
	RegCloseKey(key);
	return found;
}

static BOOL widen(const char *from, WCHAR *to, DWORD room) { return from && MultiByteToWideChar(CP_ACP, 0, from, -1, to, room); }

EXPORT LONG WINAPI TTIsEmbeddingEnabledForFacename(LPCSTR name, BOOL *enabled)
{
	WCHAR face[LF_FULLFACESIZE];
	if (!widen(name, face, ARRAYSIZE(face)))
		return NO_FACE_NAME;
	if (!enabled)
		return NO_ENABLED;
	*enabled = !is_excluded(face);
	return 0;
}

EXPORT LONG WINAPI TTIsEmbeddingEnabled(HDC canvas, BOOL *enabled)
{
	WCHAR face[LF_FULLFACESIZE];
	if (!canvas)
		return NO_DEVICE;
	if (!enabled)
		return NO_ENABLED;
	if (!GetTextFaceW(canvas, ARRAYSIZE(face), face))
		return NO_DEVICE;
	*enabled = !is_excluded(face);
	return 0;
}

EXPORT LONG WINAPI TTEnableEmbeddingForFacename(LPCSTR name, BOOL enable)
{
	WCHAR face[LF_FULLFACESIZE];
	const DWORD one = 1;
	HKEY key;
	if (!widen(name, face, ARRAYSIZE(face)))
		return NO_FACE_NAME;
	if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, excluded, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL))
		return NO_FACE_NAME;
	if (enable)
		RegDeleteValueW(key, face);
	else
		RegSetValueExW(key, face, 0, REG_DWORD, (const BYTE *)&one, sizeof one);
	RegCloseKey(key);
	return 0;
}

EXPORT LONG WINAPI TTCharToUnicode(HDC canvas, UCHAR *letters, ULONG count, USHORT *out, ULONG room, ULONG flags)
{
	CHARSETINFO known;
	if (!canvas)
		return NO_DEVICE;
	if (!letters || !count)
		return 0x2;
	if (!out || room < count)
		return 0x12;
	const UINT page = TranslateCharsetInfo((DWORD *)(ULONG_PTR)GetTextCharset(canvas), &known, TCI_SRCCHARSET) ? known.ciACP : CP_ACP;
	for (ULONG at = 0; at < count; ++at)
		if (!MultiByteToWideChar(page, 0, (const char *)&letters[at], 1, (WCHAR *)&out[at], 1))
			return 0x12;
	return 0;
}

/* ---- some of the characters ---- */

static void *__cdecl allocate(size_t size) { return HeapAlloc(GetProcessHeap(), 0, size); }
static void *__cdecl reallocate(void *block, size_t size) { return block ? HeapReAlloc(GetProcessHeap(), 0, block, size) : allocate(size); }
static void __cdecl release(void *block) { HeapFree(GetProcessHeap(), 0, block); }

enum { HMTX, HDMX, MAXP, NAME, CHANGED };
static const DWORD changed_tags[CHANGED] = {FONT_TAG('h', 'm', 't', 'x'), FONT_TAG('h', 'd', 'm', 'x'), FONT_TAG('m', 'a', 'x', 'p'), FONT_TAG('n', 'a', 'm', 'e')};

/* The longest instructions among the glyphs that stay, and which stay: the first two always do. */
static DWORD longest_instructions(font_table *tables, DWORD count, DWORD glyphs, BYTE *stays)
{
	const font_table head = *table_of(tables, count, FONT_TAG('h', 'e', 'a', 'd')), loca = *table_of(tables, count, FONT_TAG('l', 'o', 'c', 'a')),
		glyf = *table_of(tables, count, FONT_TAG('g', 'l', 'y', 'f'));
	const DWORD size = head.size >= 52 && get16(head.bytes + 50) ? 4 : 2;
	DWORD longest = 0;
	for (DWORD glyph = 0; glyph < glyphs; ++glyph) {
		stays[glyph] = glyph < 2;
		if ((glyph + 2) * size > loca.size)
			continue;
		const BYTE *const place = loca.bytes + glyph * size;
		const DWORD from = size == 4 ? get32(place) : get16(place) * 2, to = size == 4 ? get32(place + 4) : get16(place + 2) * 2;
		if (from >= to || to > glyf.size || to - from < 10)
			continue;
		stays[glyph] = TRUE;
		const DWORD contours = get16(glyf.bytes + from), length = from + 10 + contours * 2;
		if (!(contours & 0x8000) && contours && length + 2 <= to)
			longest = max(longest, get16(glyf.bytes + length));
	}
	return longest;
}
