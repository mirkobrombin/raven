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

static stream read_stream(database *from, DWORD index)
{
	stream result = {0};
	if (index >= from->streams)
		return result;
	size_t at = 1 + (size_t)from->streams;
	for (DWORD i = 0; i < index; ++i)
		if (from->directory[1 + i] != 0xffffffff)
			at += (from->directory[1 + i] + from->block - 1) / from->block;
	const DWORD size = from->directory[1 + index];
	if (size == 0xffffffff || size > from->size || at + (size + from->block - 1) / from->block > from->directory_words)
		return result;
	result.bytes = gathered(from, from->directory + at, size);
	result.size = result.bytes ? size : 0;
	return result;
}

BOOL pdb_identity(const BYTE *view, DWORD size, GUID *guid, DWORD *signature, DWORD *age)
{
	database from = {.view = view, .size = size};
	stream information = {0};
	if (open_database(&from))
		information = read_stream(&from, INFORMATION);
	if (information.size >= 28) {
		*signature = word_at(information.bytes + 4);
		*age = word_at(information.bytes + 8);
		memcpy(guid, information.bytes + 12, 16);
	}
	drop_blocks(&from.memory);
	return information.size >= 28;
}

typedef struct sections {
	const IMAGE_SECTION_HEADER *items;
	DWORD count;
} sections;

/* The address of a place in a section, both counted from 1 and from its start. */
static DWORD place(const sections *in, WORD section, DWORD offset)
{
	return section && section <= in->count ? in->items[section - 1].VirtualAddress + offset : 0;
}

static void add_symbol(module *one, DWORD rva, DWORD size, DWORD flags, DWORD tag, DWORD type, const BYTE *name, const BYTE *end)
{
	size_t length = 0;
	while (name + length < end && name[length])
		++length;
	if (!rva || !length || name + length >= end)
		return;
	symbol *made = append(&one->symbols, sizeof *made);
	if (made)
		*made = (symbol){.rva = rva, .size = size, .flags = flags, .tag = tag, .type = type, .index = one->symbols.count,
			.lead = tag == TAG_PUBLIC && length > 1 && (*name == '.' || (*name == '_' && one->machine == IMAGE_FILE_MACHINE_I386)),
			.name = keep_text(&one->memory, (const char *)name, length)};
}

static void read_symbols(module *one, const sections *in, const BYTE *at, const BYTE *end)
{
	enum { CODE = 1 };
	while (end - at >= 4) {
		const DWORD length = half_at(at), kind = half_at(at + 2);
		const BYTE *body = at + 4, *next = at + 2 + length;
		if (length < 2 || next > end)
			return;
		if (kind == PUBLIC && next - body > 10)
			add_symbol(one, place(in, half_at(body + 8), word_at(body + 4)), 0, word_at(body) & CODE || word_at(body) & 2 ? SYMFLAG_PUBLIC_CODE : 0x800, TAG_PUBLIC, 0,
				body + 10, next);
		else if ((kind == GLOBAL_FUNCTION || kind == LOCAL_FUNCTION || kind == GLOBAL_FUNCTION_ID || kind == LOCAL_FUNCTION_ID) && next - body > 35)
			add_symbol(one, place(in, half_at(body + 32), word_at(body + 28)), word_at(body + 12), 0, TAG_FUNCTION, word_at(body + 24), body + 35, next);
		else if ((kind == GLOBAL_DATA || kind == LOCAL_DATA) && next - body > 10)
			add_symbol(one, place(in, half_at(body + 8), word_at(body + 4)), plain_size(word_at(body)), kind == GLOBAL_DATA ? 0x2000000 : 0, TAG_DATA, word_at(body), body + 10, next);
		at = next;
	}
}

static const char *file_name(module *one, const stream *names, const stream *checksums, DWORD entry)
{
	if ((ULONGLONG)entry + 4 > checksums->size)
		return "";
	/* The names' stream starts with a signature, a version and the size of the text. */
	const ULONGLONG at = 12ULL + word_at(checksums->bytes + entry);
	size_t length = 0;
	if (at >= names->size)
		return "";
	const char *text = (const char *)names->bytes + at;
	while (at + length < names->size && text[length])
		++length;
	for (DWORD i = one->files.count; i--;) {
		const char *known = ((const char **)one->files.items)[i];
		if (length_of(known) == length && !memcmp(known, text, length))
			return known;
	}
	const char **made = append(&one->files, sizeof *made);
	return made ? *made = keep_text(&one->memory, text, length) : "";
}

static void read_lines(module *one, const sections *in, const stream *names, const BYTE *start, const BYTE *end)
{
	stream checksums = {0};
	for (int pass = 0; pass < 2; ++pass)
		for (const BYTE *at = start; end - at >= 8;) {
			const DWORD kind = word_at(at), size = word_at(at + 4);
			const BYTE *body = at + 8, *stop = body + size;
			if (size > (size_t)(end - body))
				break;
			at = body + ((size + 3) & ~3U);
			if (!pass) {
				if (kind == FILES)
					checksums = (stream){body, size};
			} else if (kind == LINES && size >= 12) {
				const DWORD base = place(in, half_at(body + 4), word_at(body)), covered = word_at(body + 8);
				for (body += 12; stop - body >= 12;) {
					const char *file = file_name(one, names, &checksums, word_at(body));
					const DWORD count = word_at(body + 4), length = word_at(body + 8);
					if (length < 12 || length > (size_t)(stop - body) || count > (length - 12) / 8)
						break;
					for (DWORD i = 0; i < count; ++i) {
						line *made = append(&one->lines, sizeof *made);
						if (made && base)
							*made = (line){base + word_at(body + 12 + i * 8), word_at(body + 16 + i * 8) & 0xffffff, file};
					}
					body += length;
				}
				line *last = append(&one->lines, sizeof *last);
				if (last && base)
					*last = (line){base + covered, 0, ""};
			}
		}
}

/* The stream of the source file names, found by its name in the table of named streams: the text of the names, how many there are, two
 * lists of bits and then pairs of where a name is and its stream. */
static stream source_names(database *from)
{
	const stream none = {0}, information = read_stream(from, INFORMATION);
	if (information.size < 36)
		return none;
	const BYTE *end = information.bytes + information.size, *text = information.bytes + 32, *at = text + word_at(information.bytes + 28);
	if (at < text || end - at < 12)
		return none;
	const DWORD count = word_at(at);
	at += 8;
	for (int i = 0; i < 2; ++i) {
		if (end - at < 4 || word_at(at) > (size_t)(end - at) / 4)
			return none;
		at += 4 + word_at(at) * 4;
	}
	for (DWORD i = 0; i < count && end - at >= 8; ++i, at += 8)
		if (text + word_at(at) + 7 <= end && !memcmp(text + word_at(at), "/names", 7))
			return read_stream(from, word_at(at + 4));
	return none;
}

static int by_address(const void *left, const void *right)
{
	const symbol *a = left, *b = right;
	/* At one address the function or the data comes before the name the linker published. */
	return a->rva != b->rva ? a->rva < b->rva ? -1 : 1 : a->tag != b->tag ? a->tag < b->tag ? -1 : 1 : a->index < b->index ? -1 : a->index > b->index;
}

static int by_line(const void *left, const void *right)
{
	const line *a = left, *b = right;
	return a->rva != b->rva ? a->rva < b->rva ? -1 : 1 : !a->number != !b->number ? a->number ? 1 : -1 : a->number < b->number ? -1 : a->number > b->number;
}

static void finish(module *one)
{
	symbol *symbols = one->symbols.items;
	line *lines = one->lines.items;
	DWORD kept = 0;
	sort_items(symbols, one->symbols.count, sizeof *symbols, by_address);
	for (DWORD i = 0; i < one->symbols.count; ++i)
		if (!kept || symbols[i].rva != symbols[kept - 1].rva || (symbols[i].tag != 10 && !same_text(symbols[i].name, symbols[kept - 1].name, 1)))
			symbols[kept++] = symbols[i];
	one->symbols.count = kept;
	for (DWORD i = 0; i < kept; ++i)
		symbols[i].index = i + 1;
	sort_items(lines, one->lines.count, sizeof *lines, by_line);
	/* The end of one run is where the next starts. */
	kept = 0;
	for (DWORD i = 0; i < one->lines.count; ++i)
		if (lines[i].rva && (lines[i].number || i + 1 == one->lines.count || lines[i + 1].rva != lines[i].rva))
			lines[kept++] = lines[i];
	one->lines.count = kept;
}

BOOL load_pdb(module *one, const WCHAR *path)
{
	DWORD size = 0;
	const BYTE *view = map_file(path, NULL, &size);
	database from = {.view = view, .size = size};
	stream debug = {0};
	if (!view)
		return FALSE;
	if (open_database(&from))
		debug = read_stream(&from, DEBUG_INFORMATION);
	if (debug.size >= 64) {
		const DWORD modules_size = word_at(debug.bytes + 24), published = half_at(debug.bytes + 20);
		ULONGLONG at = 64ULL + modules_size;
		for (int i = 0; i < 4; ++i)
			at += word_at(debug.bytes + 28 + i * 4);
		/* The list of the other streams ends the stream, after the names of the editor and continue table. */
		at += word_at(debug.bytes + 52);
		stream headers = {0};
		if (word_at(debug.bytes + 48) >= 12 && at + 12 <= debug.size)
			headers = read_stream(&from, half_at(debug.bytes + at + 10));
		const sections in = {(const IMAGE_SECTION_HEADER *)headers.bytes, headers.size / sizeof(IMAGE_SECTION_HEADER)};
		const stream names = source_names(&from);
		for (DWORD entry = 64; modules_size <= debug.size - 64 && entry + 64 < 64 + modules_size;) {
			const DWORD index = half_at(debug.bytes + entry + 34), symbols = word_at(debug.bytes + entry + 36), old = word_at(debug.bytes + entry + 40),
				lines = word_at(debug.bytes + entry + 44);
			/* Two names follow, of the object and of its library. */
			entry += 64;
			for (int i = 0; i < 2; ++i) {
				while (entry < 64 + modules_size && debug.bytes[entry])
					++entry;
				++entry;
			}
			entry = (entry + 3) & ~3U;
			if (index == 0xffff)
				continue;
			const stream object = read_stream(&from, index);
			if (symbols > 4 && symbols <= object.size)
				read_symbols(one, &in, object.bytes + 4, object.bytes + symbols);
			if (lines && (ULONGLONG)symbols + old + lines <= object.size)
				read_lines(one, &in, &names, object.bytes + symbols + old, object.bytes + symbols + old + lines);
		}
		const stream records = read_stream(&from, published);
		read_symbols(one, &in, records.bytes, records.bytes + records.size);
		finish(one);
	}
	drop_blocks(&from.memory);
	UnmapViewOfFile(view);
	return debug.size >= 64;
}
