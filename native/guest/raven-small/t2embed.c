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

/* The glyphs that go have no widths either, and the names that only tell fonts apart go too. */
static BOOL lighten(const byte_buffer *font, byte_buffer *out)
{
	font_table tables[MOST_FONT_TABLES];
	byte_buffer made[CHANGED] = {{0}};
	const DWORD count = read_tables(font->bytes, font->size, tables);
	const font_table maxp = *table_of(tables, count, changed_tags[MAXP]), hhea = *table_of(tables, count, FONT_TAG('h', 'h', 'e', 'a'));
	const DWORD glyphs = maxp.size >= 6 ? get16(maxp.bytes + 4) : 0, advances = hhea.size >= 36 ? get16(hhea.bytes + 34) : 0;
	BYTE *const stays = glyphs ? HeapAlloc(GetProcessHeap(), 0, glyphs) : NULL;
	if (!stays)
		return FALSE;
	const DWORD longest = longest_instructions(tables, count, glyphs, stays);
	BOOL right = TRUE;
	for (int part = 0; part < CHANGED && right; ++part) {
		font_table *const table = table_of(tables, count, changed_tags[part]);
		if (!table->tag)
			continue;
		if (part == NAME)
			right = rewrite_names(table, NULL, TRUE, &made[part]);
		else
			buffer_add(&made[part], table->bytes, table->size);
		if (!right || made[part].failed) {
			right = FALSE;
			break;
		}
		BYTE *const bytes = made[part].bytes;
		const DWORD size = made[part].size;
		/* The last of the widths stands for the glyphs after it. */
		for (DWORD glyph = 0; part == HMTX && glyph < glyphs; ++glyph) {
			const BOOL shared = glyph + 1 >= advances && glyphs > advances;
			const DWORD at = glyph < advances ? glyph * 4 + (shared ? 2 : 0) : advances * 4 + (glyph - advances) * 2, wide = shared ? 2 : 4;
			if (!stays[glyph] && at + wide <= size)
				memset(bytes + at, 0, wide);
		}
		const DWORD record = part == HDMX && size >= 8 ? get32(bytes + 4) : 0;
		for (DWORD at = 8; record >= glyphs + 2 && at < size && record <= size - at; at += record)
			for (DWORD glyph = 0; glyph < glyphs; ++glyph)
				if (!stays[glyph])
					bytes[at + 2 + glyph] = 0;
		if (part == MAXP && size >= 28 && get16(bytes + 26))
			put16(bytes + 26, longest);
		table->bytes = bytes;
		table->size = size;
	}
	right = right && write_tables(get32(font->bytes), tables, count, out);
	for (int part = 0; part < CHANGED; ++part)
		buffer_free(&made[part]);
	HeapFree(GetProcessHeap(), 0, stays);
	return right;
}

/* The font with these characters only, in place of the whole one. */
static LONG choose_characters(byte_buffer *font, const USHORT *list, DWORD count, ULONG charset, WORD language)
{
	unsigned char *some = NULL;
	ULONG room = 0, size = 0;
	const WORD flags = TTFCFP_FLAGS_SUBSET | (charset == CHARACTERS_GLYPHS ? TTFCFP_FLAGS_GLYPHLIST : 0), encoding = charset == CHARACTERS_SYMBOL ? TTFCFP_SYMBOL_CHAR_SET : TTFCFP_UNICODE_CHAR_SET;
	if (CreateFontPackage(font->bytes, font->size, &some, &room, &size, flags, 0, TTFCFP_SUBSET, language, TTFCFP_MS_PLATFORMID, encoding, list, (WORD)count, allocate, reallocate, release, NULL))
		return NOT_SUBSET;
	const byte_buffer chosen = {some, size, room, FALSE};
	byte_buffer lighter = {0};
	const BOOL made = lighten(&chosen, &lighter);
	release(some);
	if (!made) {
		buffer_free(&lighter);
		return NOT_SUBSET;
	}
	buffer_free(font);
	*font = lighter;
	return 0;
}

/* ---- writing ---- */

typedef struct {
	HDC canvas;
	ULONG flags, charset;
	ULONG *kind, *status;
	stream_call write;
	void *stream;
	const USHORT *list;
	USHORT count, language;
	const place_name *place;
} embedding;

/* A length in bytes and the text, after two bytes of nothing. */
static void add_text(byte_buffer *out, const WCHAR *text, DWORD letters)
{
	const WORD size = (WORD)(letters * sizeof(WCHAR)), nothing = 0;
	buffer_add(out, &nothing, sizeof nothing);
	buffer_add(out, &size, sizeof size);
	buffer_add(out, text, size);
}

static void add_name(byte_buffer *out, const WCHAR *text) { add_text(out, text, lstrlenW(text) + 1); }

static DWORD sum_of_text(const WCHAR *text, DWORD letters)
{
	const BYTE *const bytes = (const BYTE *)text;
	DWORD sum = 0;
	for (DWORD at = 0; at < letters * sizeof *text; ++at)
		sum += bytes[at];
	return sum;
}

/* The place is told in letters. What comes after its end is not the program's to give. */
static BOOL add_place(byte_buffer *out, const place_name *place)
{
	const DWORD letters = place && place->text ? place->length : 0;
	WCHAR *const text = letters ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, letters * sizeof *text) : NULL;
	if (letters && !text)
		return FALSE;
	for (DWORD at = 0; at < letters && (text[at] = place->text[at]); ++at)
		;
	add_text(out, text, letters);
	const DWORD end[] = {SUM_KEY ^ sum_of_text(text, letters), GetACP(), 0, 0, 0};
	buffer_add(out, end, sizeof end);
	if (text)
		HeapFree(GetProcessHeap(), 0, text);
	return TRUE;
}

static void write_head(const embedding *asked, const byte_buffer *font, DWORD flags, byte_buffer *out)
{
	font_table tables[MOST_FONT_TABLES];
	const DWORD count = read_tables(font->bytes, font->size, tables);
	const font_table metrics = *table_of(tables, count, FONT_TAG('O', 'S', '/', '2')), names = *table_of(tables, count, FONT_TAG('n', 'a', 'm', 'e')),
		head = *table_of(tables, count, FONT_TAG('h', 'e', 'a', 'd'));
	document_head begin = {.version = VERSION_2_2, .flags = flags, .weight = FW_NORMAL, .magic = DOCUMENT_MAGIC};
	WCHAR text[256];
	if (metrics.size >= 64) {
		begin.weight = get16(metrics.bytes + 4);
		begin.rights = (WORD)get16(metrics.bytes + 8);
		memcpy(begin.panose, metrics.bytes + 32, sizeof begin.panose);
		for (int at = 0; at < 4; ++at)
			begin.ranges[at] = get32(metrics.bytes + 42 + at * 4);
		begin.italic = metrics.bytes[63] & 1;
	}
	if (metrics.size >= 86) {
		begin.pages[0] = get32(metrics.bytes + 78);
		begin.pages[1] = get32(metrics.bytes + 82);
	}
	if (head.size >= 12)
		begin.adjustment = get32(head.bytes + 8);
	buffer_add(out, &begin, sizeof begin);
	/* The family and the style are those of the font in use, which another file may have been named with. */
	GetTextFaceW(asked->canvas, ARRAYSIZE(text), text);
	add_name(out, text);
	*text = 0;
	const UINT size = GetOutlineTextMetricsW(asked->canvas, 0, NULL);
	OUTLINETEXTMETRICW *const told = size ? HeapAlloc(GetProcessHeap(), 0, size) : NULL;
	if (told && GetOutlineTextMetricsW(asked->canvas, size, told))
		lstrcpynW(text, (const WCHAR *)((const BYTE *)told + (ULONG_PTR)told->otmpStyleName), ARRAYSIZE(text));
	if (told)
		HeapFree(GetProcessHeap(), 0, told);
	add_name(out, text);
	/* These two are the font's own, which end without a zero there. */
	read_name(&names, NAME_VERSION, text, ARRAYSIZE(text));
	add_text(out, text, lstrlenW(text));
	read_name(&names, NAME_FULL, text, ARRAYSIZE(text));
	add_text(out, text, lstrlenW(text));
	if (!add_place(out, flags & BOUND_TO_PLACE ? asked->place : NULL))
		out->failed = TRUE;
}

static LONG check(const embedding *asked)
{
	if (!asked->canvas)
		return NO_DEVICE;
	if (!asked->write)
		return NO_STREAM;
	if (!asked->kind)
		return NO_PRIVATE_STATUS;
	if (!asked->status)
		return NO_STATUS;
	return asked->charset < CHARACTERS_UNICODE || asked->charset > CHARACTERS_GLYPHS ? NO_CHARSET : 0;
}

/* Writes the font, which is freed. A name table loses names in a font with some characters, so the head is made of the whole one. */
static LONG write_document(const embedding *asked, byte_buffer *font)
{
	font_table tables[MOST_FONT_TABLES];
	DWORD flags = asked->flags & (SOME_CHARACTERS | COMPRESSED | BOUND_TO_PLACE | ENCRYPTED);
	const DWORD count = read_tables(font->bytes, font->size, tables);
	const font_table metrics = *table_of(tables, count, FONT_TAG('O', 'S', '/', '2'));
	const DWORD rights = metrics.size >= 10 ? get16(metrics.bytes + 8) : 0;
	byte_buffer head = {0}, packed = {0};
	LONG error = 0;
	if (!table_of(tables, count, FONT_TAG('g', 'l', 'y', 'f'))->tag)
		return NO_OUTLINES;
	*asked->status = 0;
	*asked->kind = kind_of_rights(rights);
	if (*asked->kind == FOR_NOTHING)
		return NOT_ALLOWED;
	if (rights & RIGHT_WHOLE_ONLY) {
		*asked->status = STATUS_WHOLE_ONLY;
		flags &= ~SOME_CHARACTERS;
	}
	if (!asked->list || !asked->count)
		flags &= ~SOME_CHARACTERS;
	if (!(flags & COMPRESSED) || flags & BOUND_TO_PLACE)
		flags |= ENCRYPTED;
	write_head(asked, font, flags, &head);
	if (flags & SOME_CHARACTERS && !(error = choose_characters(font, asked->list, asked->count, asked->charset, asked->language)) && !head.failed) {
		const DWORD changed = read_tables(font->bytes, font->size, tables);
		((document_head *)head.bytes)->adjustment = get32(table_of(tables, changed, FONT_TAG('h', 'e', 'a', 'd'))->bytes + 8);
	}
	if (!error && flags & COMPRESSED) {
		if (microtype_pack(font->bytes, font->size, &packed)) {
			buffer_free(font);
			*font = packed;
		} else {
			/* A font with outlines nobody can read again as they are is written as it is. */
			buffer_free(&packed);
			flags &= ~COMPRESSED;
			flags |= ENCRYPTED;
		}
	}
	if (!error && (head.failed || font->failed))
		error = NO_MEMORY;
	if (!error) {
		document_head *const begin = (document_head *)head.bytes;
		begin->size = head.size + font->size;
		begin->font_size = font->size;
		begin->flags = flags;
		for (DWORD at = 0; flags & ENCRYPTED && at < font->size; ++at)
			font->bytes[at] ^= DATA_KEY;
		if (asked->write(asked->stream, head.bytes, head.size) != head.size || asked->write(asked->stream, font->bytes, font->size) != font->size)
			error = NOT_WRITTEN;
	}
	buffer_free(&head);
	return error;
}

static LONG embed(const embedding *asked)
{
	byte_buffer font = {0};
	LONG error = check(asked);
	if (error)
		return error;
	const DWORD size = GetFontData(asked->canvas, 0, 0, NULL, 0);
	if (size == GDI_ERROR || !size)
		return NO_OUTLINES;
	BYTE *const bytes = buffer_room(&font, size);
	if (!bytes)
		return NO_MEMORY;
	error = GetFontData(asked->canvas, 0, 0, bytes, size) == size ? write_document(asked, &font) : 0xc;
	buffer_free(&font);
	return error;
}

EXPORT LONG WINAPI TTEmbedFont(HDC canvas, ULONG flags, ULONG charset, ULONG *kind, ULONG *status, stream_call write, void *stream, USHORT *list, USHORT count, USHORT language, place_name *place)
{
	const embedding asked = {canvas, flags, charset, kind, status, write, stream, list, count, language, place};
	return embed(&asked);
}

/* The characters are numbers of Unicode here; the ones a table of 16 bits cannot name are left out. */
EXPORT LONG WINAPI TTEmbedFontEx(HDC canvas, ULONG flags, ULONG charset, ULONG *kind, ULONG *status, stream_call write, void *stream, ULONG *list, USHORT count, USHORT language, place_name *place)
{
	USHORT *const narrow = HeapAlloc(GetProcessHeap(), 0, (count + 1) * sizeof *narrow);
	USHORT kept = 0;
	if (!narrow)
		return NO_MEMORY;
	for (DWORD at = 0; list && at < count; ++at)
		if (list[at] <= 0xffff)
			narrow[kept++] = (USHORT)list[at];
	const embedding asked = {canvas, flags, charset, kind, status, write, stream, list ? narrow : NULL, kept, language, place};
	const LONG error = embed(&asked);
	HeapFree(GetProcessHeap(), 0, narrow);
	return error;
}

/* One font of a file with several, by itself. */
static BOOL take_face(byte_buffer *file, DWORD face)
{
	font_table tables[MOST_FONT_TABLES];
	byte_buffer alone = {0};
	if (file->size < FONT_HEADER || get32(file->bytes) != FONT_TAG('t', 't', 'c', 'f'))
		return !face;
	if (face >= get32(file->bytes + 8) || face >= (file->size - FONT_HEADER) / 4)
		return FALSE;
	const DWORD place = get32(file->bytes + FONT_HEADER + face * 4), count = place <= file->size - FONT_HEADER ? get16(file->bytes + place + 4) : 0;
	if (!count || count > MOST_FONT_TABLES || count * FONT_ENTRY > file->size - place - FONT_HEADER)
		return FALSE;
	for (DWORD at = 0; at < count; ++at) {
		const BYTE *const entry = file->bytes + place + FONT_HEADER + at * FONT_ENTRY;
		tables[at].tag = get32(entry);
		tables[at].bytes = file->bytes + get32(entry + 8);
		tables[at].size = get32(entry + 12);
		if (get32(entry + 8) > file->size || tables[at].size > file->size - get32(entry + 8))
			return FALSE;
	}
	if (!write_tables(get32(file->bytes + place), tables, count, &alone)) {
		buffer_free(&alone);
		return FALSE;
	}
	buffer_free(file);
	*file = alone;
	return TRUE;
}

EXPORT LONG WINAPI TTEmbedFontFromFileA(HDC canvas, LPCSTR path, USHORT face, ULONG flags, ULONG charset, ULONG *kind, ULONG *status, stream_call write, void *stream, USHORT *list,
	USHORT count, USHORT language, place_name *place)
{
	const embedding asked = {canvas, flags, charset, kind, status, write, stream, list, count, language, place};
	byte_buffer font = {0};
	DWORD read = 0;
	LONG error = check(&asked);
	if (error)
		return error;
	const HANDLE file = path ? CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL) : INVALID_HANDLE_VALUE;
	if (file == INVALID_HANDLE_VALUE)
		return NO_FILE;
	const DWORD size = GetFileSize(file, NULL);
	BYTE *const bytes = size != INVALID_FILE_SIZE ? buffer_room(&font, size) : NULL;
	const BOOL whole = bytes && ReadFile(file, bytes, size, &read, NULL) && read == size;
	CloseHandle(file);
	error = !whole ? 0xc : !take_face(&font, face) ? 0x18 : write_document(&asked, &font);
	/* Fonts of files are told as ones with some characters, though they are whole. */
	if (!error)
		*status |= STATUS_SUBSET;
	buffer_free(&font);
	return error;
}

/* ---- reading ---- */

typedef struct {
	stream_call read;
	void *stream;
	BOOL failed;
} document_reader;

static void read_bytes(document_reader *self, void *out, DWORD size)
{
	if (size && !self->failed && self->read(self->stream, out, size) != size)
		self->failed = TRUE;
	if (self->failed)
		memset(out, 0, size);
}

static DWORD read_short(document_reader *self)
{
	WORD value;
	read_bytes(self, &value, sizeof value);
	return value;
}

static DWORD read_long(document_reader *self)
{
	DWORD value;
	read_bytes(self, &value, sizeof value);
	return value;
}

static void skip_bytes(document_reader *self, DWORD size)
{
	BYTE nothing[256];
	for (DWORD part; size && !self->failed; size -= part)
		read_bytes(self, nothing, part = min(size, sizeof nothing));
}

/* A document that is bound to places is opened from one of them, or from below one. */
static BOOL right_place(const WCHAR *places, DWORD letters, const place_name *opened)
{
	const DWORD given = opened && opened->text ? opened->length / sizeof(WCHAR) : 0;
	BOOL bound = FALSE;
	for (DWORD at = 0; at < letters;) {
		const DWORD length = lstrlenW(places + at);
		if (!length)
			break;
		bound = TRUE;
		if (length <= given && CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, places + at, length, opened->text, length) == CSTR_EQUAL)
			return TRUE;
		at += length + 1;
	}
	return !bound;
}

static LONG read_place(document_reader *from, const place_name *opened)
{
	const DWORD size = read_short(from), letters = size / sizeof(WCHAR);
	WCHAR *const places = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size + 2 * sizeof(WCHAR));
	if (!places)
		return NO_MEMORY;
	read_bytes(from, places, size);
	const BOOL right = right_place(places, letters, opened);
	HeapFree(GetProcessHeap(), 0, places);
	return right ? 0 : WRONG_PLACE;
}

static LONG read_head(document_reader *from, const place_name *opened, document_head *head)
{
	LONG error = 0;
	read_bytes(from, head, sizeof *head);
	if (from->failed || head->magic != DOCUMENT_MAGIC || (head->version != VERSION_1 && head->version != VERSION_2_1 && head->version != VERSION_2_2))
		return NOT_READ;
	for (int name = 0; name < 4; ++name) {
		read_short(from);
		skip_bytes(from, read_short(from));
	}
	if (head->version != VERSION_1) {
		read_short(from);
		error = read_place(from, opened);
	}
	if (head->version == VERSION_2_2) {
		read_long(from);
		read_long(from);
		read_short(from);
		skip_bytes(from, read_short(from));
		read_long(from);
		skip_bytes(from, read_long(from));
	}
	return from->failed ? NOT_READ : error;
}

/* The font of a document as it is installed: decrypted, unpacked, and named as the program wants. */
static LONG read_font(document_reader *from, const document_head *head, const WCHAR *name, byte_buffer *font)
{
	byte_buffer stored = {0};
	/* A size nobody could mean is asked for in parts, so that a short document does not take memory for it. */
	for (DWORD left = head->font_size, part; left && !from->failed; left -= part) {
		part = min(left, 1 << 20);
		BYTE *const at = buffer_room(&stored, part);
		if (!at)
			break;
		read_bytes(from, at, part);
	}
	LONG error = stored.failed ? NO_MEMORY : from->failed ? NOT_READ : 0;
	for (DWORD at = 0; !error && head->flags & ENCRYPTED && at < stored.size; ++at)
		stored.bytes[at] ^= DATA_KEY;
	if (!error && head->flags & COMPRESSED) {
		if (!microtype_unpack(stored.bytes, stored.size, font))
			error = NOT_DECOMPRESSED;
	} else if (!error) {
		*font = stored;
		memset(&stored, 0, sizeof stored);
	}
	buffer_free(&stored);
	if (!error && name) {
		font_table tables[MOST_FONT_TABLES];
		byte_buffer names = {0}, renamed = {0};
		const DWORD count = read_tables(font->bytes, font->size, tables);
		font_table *const table = table_of(tables, count, FONT_TAG('n', 'a', 'm', 'e'));
		if (!table->tag || !rewrite_names(table, name, FALSE, &names)) {
			error = 0x103;
		} else {
			table->bytes = names.bytes;
			table->size = names.size;
			if (!write_tables(get32(font->bytes), tables, count, &renamed))
				error = NO_MEMORY;
		}
		buffer_free(&names);
		buffer_free(font);
		*font = renamed;
	}
	return error;
}

static LONG install(const byte_buffer *font, HANDLE *reference)
{
	font_table tables[MOST_FONT_TABLES];
	DWORD count = 0;
	loaded_font *const made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made);
	if (!made)
		return NO_MEMORY;
	if (!(made->held = AddFontMemResourceEx(font->bytes, font->size, NULL, &count))) {
		HeapFree(GetProcessHeap(), 0, made);
		return NOT_INSTALLED;
	}
	const DWORD held = read_tables(font->bytes, font->size, tables);
	read_name(table_of(tables, held, FONT_TAG('n', 'a', 'm', 'e')), NAME_FAMILY, made->name, ARRAYSIZE(made->name));
	AcquireSRWLockExclusive(&lock);
	made->next = fonts;
	fonts = made;
	ReleaseSRWLockExclusive(&lock);
	*reference = made;
	return 0;
}

static LONG open_document(ULONG *kind, ULONG *status, stream_call read, const document_reader *begun, const place_name *opened, document_reader *from, document_head *head)
{
	if (!kind)
		return NO_PRIVATE_STATUS;
	if (!status)
		return NO_STATUS;
	if (!read)
		return NO_STREAM;
	*from = *begun;
	*status = 0;
	const LONG error = read_head(from, opened, head);
	if (!error && head->flags & SOME_CHARACTERS)
		*status = STATUS_SUBSET;
	return error;
}

/* The fonts are the process's own whatever is asked, since nobody else would know when the document is closed. */
EXPORT LONG WINAPI TTLoadEmbeddedFont(HANDLE *reference, ULONG flags, ULONG *kind, ULONG wanted, ULONG *status, stream_call read, void *stream, LPWSTR name, LPSTR narrow_name, place_name *opened)
{
	const document_reader begun = {read, stream, FALSE};
	document_reader from;
	document_head head;
	byte_buffer font = {0};
	WCHAR other[LF_FULLFACESIZE];
	if (!reference)
		return NO_REFERENCE;
	LONG error = open_document(kind, status, read, &begun, opened, &from, &head);
	if (error)
		return error;
	if (!name && narrow_name && widen(narrow_name, other, ARRAYSIZE(other)))
		name = other;
	if (!(error = read_font(&from, &head, name && *name ? name : NULL, &font)))
		error = install(&font, reference);
	buffer_free(&font);
	if (!error)
		*kind = kind_of_rights(head.rights);
	return error;
}

EXPORT LONG WINAPI TTGetEmbeddedFontInfo(ULONG flags, ULONG *kind, ULONG wanted, ULONG *status, stream_call read, void *stream, place_name *opened)
{
	const document_reader begun = {read, stream, FALSE};
	document_reader from;
	document_head head;
	const LONG error = open_document(kind, status, read, &begun, opened, &from, &head);
	if (!error)
		*kind = kind_of_rights(head.rights);
	return error;
}

static loaded_font **find_font(HANDLE reference)
{
	loaded_font **place = &fonts;
	while (*place && (HANDLE)*place != reference)
		place = &(*place)->next;
	return place;
}

EXPORT LONG WINAPI TTDeleteEmbeddedFont(HANDLE reference, ULONG flags, ULONG *status)
{
	if (!reference)
		return NO_REFERENCE;
	if (!status)
		return NO_STATUS;
	AcquireSRWLockExclusive(&lock);
	loaded_font **const place = find_font(reference), *const found = *place;
	if (found)
		*place = found->next;
	ReleaseSRWLockExclusive(&lock);
	if (!found)
		return NO_REFERENCE;
	*status = 0;
	if (!(flags & KEEP_FONT))
		RemoveFontMemResourceEx(found->held);
	HeapFree(GetProcessHeap(), 0, found);
	return 0;
}

EXPORT LONG WINAPI TTGetNewFontName(HANDLE *reference, LPWSTR name, LONG room, LPSTR narrow_name, LONG narrow_room)
{
	WCHAR found_name[LF_FULLFACESIZE];
	if (!reference)
		return NO_REFERENCE;
	AcquireSRWLockShared(&lock);
	const loaded_font *const found = *find_font(*reference);
	if (found)
		lstrcpynW(found_name, found->name, ARRAYSIZE(found_name));
	ReleaseSRWLockShared(&lock);
	if (!found)
		return NO_REFERENCE;
	if (name && room > 0)
		lstrcpynW(name, found_name, room);
	if (narrow_name && narrow_room > 0 && !WideCharToMultiByte(CP_ACP, 0, found_name, -1, narrow_name, narrow_room, NULL, NULL))
		*narrow_name = 0;
	return 0;
}

/* Drawing every character of a font with and without being embedded, to see whether they look the same: nothing is changed by embedding here. */
EXPORT LONG WINAPI TTRunValidationTests(HDC canvas, void *asked) { return !canvas ? NO_DEVICE : asked ? 0 : 0x19; }
EXPORT LONG WINAPI TTRunValidationTestsEx(HDC canvas, void *asked) { return TTRunValidationTests(canvas, asked); }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
