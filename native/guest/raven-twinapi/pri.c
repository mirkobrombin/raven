/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The package resource index (resources.pri) an app keeps its strings in, read for ResourceLoader:
 *
 * - The file starts with a header naming its format (mrm_pri0 to mrm_pri3, or mrm_prif) and where its table of sections is, and ends
 *   with a footer that repeats its size. Each section has a header with its 16-byte identifier and length, and a footer with both again.
 * - The descriptor ([mrm_pridescex]) lists the sections of each kind and which resource map is the primary one.
 * - A hierarchical schema ([mrm_hschema] or [mrm_hschemaex]) names the scopes and items of a map, each under its parent scope, the names
 *   in UTF-16 or in ASCII.
 * - The decision info ([mrm_decn_info]) holds the qualifiers (language, scale, contrast...), the sets of them, and the decisions, each a
 *   list of qualifier sets.
 * - A resource map ([mrm_res_map__] or [mrm_res_map2_]) gives each item a decision and one candidate value for each qualifier set of it,
 *   the value kept in the map itself or in a data item section ([mrm_dataitem]).
 *
 * Every offset and count read from the file is checked against the part of the file it has to stay inside: the file is the app's.
 */
#include "object.h"

#define SECTION_HEADER 32
#define SECTION_FOOTER 8
#define NOT_IN_MAP ((HRESULT)0x80073b1f)
#define NOT_NAMED ((HRESULT)0x80073b17)

/* The value types a map's candidates are of. */
enum { VALUE_STRING, VALUE_PATH, VALUE_EMBEDDED, VALUE_ASCII_STRING, VALUE_UTF8_STRING, VALUE_ASCII_PATH, VALUE_UTF8_PATH };
/* The qualifier types of the decision info. */
enum { QUALIFIER_LANGUAGE, QUALIFIER_CONTRAST, QUALIFIER_SCALE, QUALIFIER_HOME_REGION, QUALIFIER_TARGET_SIZE, QUALIFIER_LAYOUT_DIRECTION,
	QUALIFIER_THEME, QUALIFIER_ALTERNATE_FORM, QUALIFIER_DX_FEATURE_LEVEL, QUALIFIER_CONFIGURATION, QUALIFIER_DEVICE_FAMILY };

struct span {
	const BYTE *at;
	DWORD size;
};

/* Reads from a span in order; anything past its end marks it bad and reads as zero. */
struct cursor {
	struct span span;
	DWORD at;
	BOOL bad;
};

static BOOL inside(struct span span, DWORD offset, DWORD size) { return offset <= span.size && size <= span.size - offset; }

static struct span part(struct span span, DWORD offset, DWORD size)
{
	struct span made = {NULL, 0};
	if (inside(span, offset, size)) {
		made.at = span.at + offset;
		made.size = size;
	}
	return made;
}

static WORD word_at(const BYTE *at) { return (WORD)(at[0] | at[1] << 8); }
static DWORD dword_at(const BYTE *at) { return at[0] | at[1] << 8 | at[2] << 16 | (DWORD)at[3] << 24; }

static const BYTE *take(struct cursor *cursor, DWORD size)
{
	if (cursor->bad || !inside(cursor->span, cursor->at, size)) {
		cursor->bad = TRUE;
		return NULL;
	}
	const BYTE *at = cursor->span.at + cursor->at;
	cursor->at += size;
	return at;
}

static WORD take16(struct cursor *cursor)
{
	const BYTE *at = take(cursor, 2);
	return at ? word_at(at) : 0;
}

static DWORD take32(struct cursor *cursor)
{
	const BYTE *at = take(cursor, 4);
	return at ? dword_at(at) : 0;
}

/* A table of entries of one size, taken whole from a cursor. */
static struct span take_table(struct cursor *cursor, DWORD count, DWORD size)
{
	struct span table = {NULL, 0};
	if (size && count > MAXDWORD / size) {
		cursor->bad = TRUE;
		return table;
	}
	table.at = take(cursor, count * size);
	table.size = table.at ? count * size : 0;
	return table;
}

struct section {
	char id[16];
	struct span content;
};

/* A name of the schema, upper case, and the item it names. */
struct name_entry {
	WCHAR *name;
	UINT32 item;
};

struct map {
	WCHAR *unique_name, *name;
	struct span types, item_groups, info_groups, infos, candidates, strings;
	/* The large tables some maps add after the small ones, each entry twice as wide. */
	struct span large_item_groups, large_info_groups, large_infos;
	UINT32 decision_section, item_count;
	/* The items' full names, upper case, in a table hashed by name, and as the file has them, by item. */
	struct name_entry *names;
	UINT32 name_slots;
	WCHAR **item_names;
};

struct pri {
	HANDLE file, mapping;
	struct span view;
	struct section *sections;
	UINT32 section_count;
	struct map *maps;
	UINT32 map_count, primary;
};

static const struct section *section_of(const struct pri *pri, UINT32 index, const char *id)
{
	if (index >= pri->section_count || memcmp(pri->sections[index].id, id, 16))
		return NULL;
	return &pri->sections[index];
}

static UINT32 name_hash(const WCHAR *name)
{
	UINT32 hash = 2166136261u;
	for (; *name; ++name)
		hash = (hash ^ *name) * 16777619u;
	return hash;
}

static WCHAR *upper_copy(const WCHAR *text, UINT32 length)
{
	WCHAR *copy = ALLOC(((SIZE_T)length + 1) * sizeof(WCHAR));
	if (!copy)
		return NULL;
	memcpy(copy, text, (SIZE_T)length * sizeof(WCHAR));
	if (length)
		CharUpperBuffW(copy, length);
	return copy;
}

/* The text of a null-terminated name inside a span, UTF-16 or ASCII, at most MAX_PATH characters. */
static BOOL name_at(struct span span, DWORD offset, BOOL ascii, WCHAR *out, UINT32 *length)
{
	*length = 0;
	for (;;) {
		WCHAR character;
		if (ascii) {
			if (!inside(span, offset, 1))
				return FALSE;
			character = span.at[offset++];
		} else {
			if (!inside(span, offset, 2))
				return FALSE;
			character = word_at(span.at + offset);
			offset += 2;
		}
		if (!character)
			return TRUE;
		if (*length >= MAX_PATH - 1)
			return FALSE;
		out[(*length)++] = character;
	}
}

/* The schema of a map: every node, scope or item, has a parent node, a name and the index of the scope or item it is. The items' full
 * names are their scopes' names from the one below the root, joined with '/'. */
static HRESULT read_schema(struct pri *pri, const struct section *section, struct map *map)
{
	const BOOL extended = !memcmp(section->id, "[mrm_hschemaex] ", 16);
	struct cursor cursor = {section->content, 0, FALSE};
	if (!section->content.size)
		return S_OK;
	if (take16(&cursor) != 1)
		return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
	const WORD unique_length = take16(&cursor), name_length = take16(&cursor);
	take16(&cursor);
	BOOL ascii_names = FALSE;
	if (extended) {
		const BYTE *kind = take(&cursor, 16);
		if (!kind || (memcmp(kind, "[def_hnamesx]  ", 16) && memcmp(kind, "[def_hnames]   ", 16)))
			return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
		ascii_names = !memcmp(kind, "[def_hnamesx]  ", 16);
	}
	take(&cursor, 12);
	const DWORD scopes = take32(&cursor), items = take32(&cursor);
	struct span unique = take_table(&cursor, unique_length, 2), simple = take_table(&cursor, name_length, 2);
	take16(&cursor);
	take(&cursor, 16);
	const DWORD unicode_length = take32(&cursor);
	take32(&cursor);
	const DWORD ascii_length = ascii_names ? take32(&cursor) : 0;
	if (scopes > 0xffff || items > 0xffff)
		return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
	const DWORD nodes = scopes + items;
	struct span infos = take_table(&cursor, nodes, 12);
	take_table(&cursor, scopes, 8);
	take_table(&cursor, items, 2);
	struct span unicode = take_table(&cursor, unicode_length, 2), ascii = take_table(&cursor, ascii_length, 1);
	if (cursor.bad)
		return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
	/* Both names are kept with a terminator of their own after what the file holds, which may end in nulls. */
	map->unique_name = ALLOC(unique.size + sizeof(WCHAR));
	map->name = ALLOC(simple.size + sizeof(WCHAR));
	if (!map->unique_name || !map->name)
		return E_OUTOFMEMORY;
	if (unique.size)
		memcpy(map->unique_name, unique.at, unique.size);
	if (simple.size)
		memcpy(map->name, simple.at, simple.size);
	/* Each node's parent is a node; a node is the root when it is its own parent. Names are built root first, so a node's chain of
	 * parents is followed at most as deep as there are nodes. */
	map->item_count = items;
	map->name_slots = 1;
	while (map->name_slots < items * 2)
		map->name_slots <<= 1;
	map->names = ALLOC((SIZE_T)map->name_slots * sizeof(struct name_entry));
	map->item_names = ALLOC(((SIZE_T)items + 1) * sizeof(WCHAR *));
	if (!map->names || !map->item_names)
		return E_OUTOFMEMORY;
	WCHAR path[MAX_PATH], piece[MAX_PATH];
	for (DWORD node = 0; node < nodes; ++node) {
		const BYTE *info = infos.at + node * 12;
		if (word_at(info + 10) >= (info[7] & 0x10 ? scopes : items))
			return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
		if (info[7] & 0x10)
			continue;
		/* The names from the item up to the root, then turned around. */
		UINT32 length = 0, depth = 0;
		DWORD at = node;
		for (;;) {
			const BYTE *here = infos.at + at * 12;
			const DWORD parent = word_at(here);
			if (parent >= nodes || ++depth > nodes)
				return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
			const BOOL root = parent == at;
			UINT32 piece_length = 0;
			if (word_at(here + 2)) {
				const DWORD offset = word_at(here + 8) | (DWORD)(here[7] & 0xf) << 16;
				const BOOL in_ascii = (here[7] & 0x20) != 0;
				if (!name_at(in_ascii ? ascii : unicode, in_ascii ? offset : offset * 2, in_ascii, piece, &piece_length))
					return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
			}
			if (root)
				break;
			if (length + piece_length + 1 >= MAX_PATH)
				return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
			/* Pieces are gathered last to first, each reversed, and the whole reversed at the end. */
			if (length)
				path[length++] = L'/';
			for (UINT32 index = 0; index < piece_length; ++index)
				path[length++] = piece[piece_length - 1 - index];
			at = parent;
		}
		for (UINT32 index = 0; index < length / 2; ++index) {
			const WCHAR swap = path[index];
			path[index] = path[length - 1 - index];
			path[length - 1 - index] = swap;
		}
		const UINT32 item = word_at(info + 10);
		if (map->item_names[item])
			return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
		WCHAR *name = upper_copy(path, length);
		map->item_names[item] = ALLOC(((SIZE_T)length + 1) * sizeof(WCHAR));
		if (!name || !map->item_names[item]) {
			FREE(name);
			return E_OUTOFMEMORY;
		}
		memcpy(map->item_names[item], path, (SIZE_T)length * sizeof(WCHAR));
		UINT32 slot = name_hash(name) & (map->name_slots - 1);
		while (map->names[slot].name)
			slot = (slot + 1) & (map->name_slots - 1);
		map->names[slot].name = name;
		map->names[slot].item = item;
	}
	(void)pri;
	return S_OK;
}

/* A resource map: its tables are kept where they are in the file, and its schema is read into names. */
static HRESULT read_map(struct pri *pri, const struct section *section, struct map *map)
{
	struct cursor cursor = {section->content, 0, FALSE};
	const WORD environment_length = take16(&cursor);
	take16(&cursor);
	const WORD schema = take16(&cursor), schema_reference = take16(&cursor);
	map->decision_section = take16(&cursor);
	const WORD types = take16(&cursor), item_groups = take16(&cursor), info_groups = take16(&cursor);
	const DWORD infos = take32(&cursor), candidates = take32(&cursor), strings = take32(&cursor), large = take32(&cursor);
	take(&cursor, environment_length);
	take(&cursor, schema_reference);
	map->types = take_table(&cursor, types, 8);
	map->item_groups = take_table(&cursor, item_groups, 4);
	map->info_groups = take_table(&cursor, info_groups, 4);
	map->infos = take_table(&cursor, infos, 4);
	struct span large_tables = take_table(&cursor, large, 1);
	map->candidates = take_table(&cursor, candidates, 8);
	map->strings = take_table(&cursor, strings, 1);
	if (cursor.bad)
		return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
	if (large) {
		struct cursor tables = {large_tables, 0, FALSE};
		const DWORD large_item_groups = take32(&tables), large_info_groups = take32(&tables), large_infos = take32(&tables);
		map->large_item_groups = take_table(&tables, large_item_groups, 8);
		map->large_info_groups = take_table(&tables, large_info_groups, 8);
		map->large_infos = take_table(&tables, large_infos, 8);
		if (tables.bad)
			return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
	}
	for (DWORD index = 0; index < types; ++index)
		if (dword_at(map->types.at + index * 8) != 4)
			return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
	const struct section *names = section_of(pri, schema, "[mrm_hschemaex] ");
	if (!names)
		names = section_of(pri, schema, "[mrm_hschema]  ");
	if (!names || !section_of(pri, map->decision_section, "[mrm_decn_info]"))
		return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
	return read_schema(pri, names, map);
}

static void free_maps(struct pri *pri)
{
	for (UINT32 index = 0; index < pri->map_count; ++index) {
		struct map *map = &pri->maps[index];
		for (UINT32 slot = 0; map->names && slot < map->name_slots; ++slot)
			FREE(map->names[slot].name);
		for (UINT32 item = 0; map->item_names && item < map->item_count; ++item)
			FREE(map->item_names[item]);
		FREE(map->names);
		FREE(map->item_names);
		FREE(map->unique_name);
		FREE(map->name);
	}
	FREE(pri->maps);
	pri->maps = NULL;
	pri->map_count = 0;
}

void pri_free(struct pri *pri)
{
	if (!pri)
		return;
	free_maps(pri);
	FREE(pri->sections);
	if (pri->view.at)
		UnmapViewOfFile(pri->view.at);
	if (pri->mapping)
		CloseHandle(pri->mapping);
	if (pri->file != INVALID_HANDLE_VALUE)
		CloseHandle(pri->file);
	FREE(pri);
}

static HRESULT read_file(struct pri *pri)
{
	static const char *const formats[] = {"mrm_pri0", "mrm_pri1", "mrm_pri2", "mrm_pri3", "mrm_prif"};
	struct cursor cursor = {pri->view, 0, FALSE};
	const BYTE *magic = take(&cursor, 8);
	BOOL known = FALSE;
	for (size_t index = 0; magic && index < ARRAYSIZE(formats); ++index)
		known = known || !memcmp(magic, formats[index], 8);
	if (!known || take16(&cursor) != 0 || take16(&cursor) != 1)
		return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
	const DWORD total = take32(&cursor), toc = take32(&cursor), start = take32(&cursor);
	const WORD count = take16(&cursor);
	if (take16(&cursor) != 0xffff || take32(&cursor) != 0 || cursor.bad || total < 32 + 16 || total > pri->view.size)
		return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
	const struct span file = {pri->view.at, total};
	const BYTE *footer = file.at + total - 16;
	if (dword_at(footer) != 0xdefffade || dword_at(footer + 4) != total || memcmp(footer + 8, magic, 8))
		return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
	const struct span table = part(file, toc, (DWORD)count * 32);
	if (!table.at || !(pri->sections = ALLOC(((SIZE_T)count + 1) * sizeof(struct section))))
		return table.at ? E_OUTOFMEMORY : HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
	pri->section_count = count;
	for (WORD index = 0; index < count; ++index) {
		const BYTE *entry = table.at + index * 32;
		const DWORD offset = dword_at(entry + 24), length = dword_at(entry + 28);
		if (offset > MAXDWORD - start)
			return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
		const struct span whole = part(file, start + offset, length);
		if (!whole.at || length < SECTION_HEADER + SECTION_FOOTER || memcmp(whole.at, entry, 16) || dword_at(whole.at + 24) != length ||
			dword_at(whole.at + length - 8) != 0xdef5fade || dword_at(whole.at + length - 4) != length)
			return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
		memcpy(pri->sections[index].id, entry, 16);
		pri->sections[index].content = part(whole, SECTION_HEADER, length - SECTION_HEADER - SECTION_FOOTER);
	}
	/* The descriptor: its counts of each kind of section, then their indices in the same order. */
	const struct section *descriptor = NULL;
	for (UINT32 index = 0; index < pri->section_count && !descriptor; ++index)
		descriptor = section_of(pri, index, "[mrm_pridescex]");
	if (!descriptor)
		return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
	struct cursor read = {descriptor->content, 0, FALSE};
	take(&read, 6);
	const WORD schemas = take16(&read), decisions = take16(&read), maps = take16(&read), primary = take16(&read);
	const WORD files = take16(&read), data = take16(&read);
	take16(&read);
	take_table(&read, (DWORD)schemas + decisions, 2);
	struct span map_list = take_table(&read, maps, 2);
	take_table(&read, (DWORD)files + data, 2);
	if (read.bad || !(pri->maps = ALLOC(((SIZE_T)maps + 1) * sizeof(struct map))))
		return read.bad ? HRESULT_FROM_WIN32(ERROR_INVALID_DATA) : E_OUTOFMEMORY;
	pri->primary = MAXDWORD;
	for (WORD index = 0; index < maps; ++index) {
		const WORD number = word_at(map_list.at + index * 2);
		const struct section *section = section_of(pri, number, "[mrm_res_map2_]");
		if (!section)
			section = section_of(pri, number, "[mrm_res_map__]");
		if (!section)
			return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
		const HRESULT result = read_map(pri, section, &pri->maps[pri->map_count++]);
		if (FAILED(result))
			return result;
		if (number == primary)
			pri->primary = index;
	}
	return S_OK;
}

HRESULT pri_open(const WCHAR *path, struct pri **out)
{
	*out = NULL;
	struct pri *pri = ALLOC(sizeof *pri);
	if (!pri)
		return E_OUTOFMEMORY;
	pri->file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	LARGE_INTEGER size = {0};
	HRESULT result = S_OK;
	if (pri->file == INVALID_HANDLE_VALUE || !GetFileSizeEx(pri->file, &size))
		result = HRESULT_FROM_WIN32(GetLastError());
	else if (size.QuadPart < 48 || size.QuadPart > MAXDWORD)
		result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
	else if (!(pri->mapping = CreateFileMappingW(pri->file, NULL, PAGE_READONLY, 0, 0, NULL)) ||
		!(pri->view.at = MapViewOfFile(pri->mapping, FILE_MAP_READ, 0, 0, 0)))
		result = HRESULT_FROM_WIN32(GetLastError());
	if (SUCCEEDED(result)) {
		pri->view.size = (DWORD)size.QuadPart;
		result = read_file(pri);
	}
	if (FAILED(result)) {
		pri_free(pri);
		return result;
	}
	*out = pri;
	return S_OK;
}

/* The map named by its unique name (ms-appx://Name/) or its name, or the primary map for none. */
static BOOL map_named(const struct pri *pri, const WCHAR *name, UINT32 *index)
{
	if (!name || !*name) {
		*index = pri->primary;
		return pri->primary < pri->map_count;
	}
	for (UINT32 at = 0; at < pri->map_count; ++at) {
		const struct map *map = &pri->maps[at];
		/* The unique name of an app's map is ms-appx://<name>/, and it is named by both. */
		const int length = lstrlenW(name);
		if (CompareStringOrdinal(map->name, -1, name, -1, TRUE) == CSTR_EQUAL ||
			CompareStringOrdinal(map->unique_name, -1, name, -1, TRUE) == CSTR_EQUAL ||
			(lstrlenW(map->unique_name) == 10 + length + 1 && CompareStringOrdinal(map->unique_name, 10, L"ms-appx://", 10, TRUE) == CSTR_EQUAL &&
				CompareStringOrdinal(map->unique_name + 10, length, name, length, TRUE) == CSTR_EQUAL && map->unique_name[10 + length] == L'/')) {
			*index = at;
			return TRUE;
		}
	}
	return FALSE;
}

/* Where the item's candidates start and its decision: the item groups give each run of items a group of item infos, and a group past
 * the last one stands for a single item info, the one at its number less the count of groups. */
static BOOL item_info(const struct map *map, UINT32 item, UINT32 *decision, UINT32 *first)
{
	const UINT32 small_groups = map->info_groups.size / 4, groups = small_groups + map->large_info_groups.size / 8;
	const UINT32 small_infos = map->infos.size / 4, infos = small_infos + map->large_infos.size / 8;
	const UINT32 runs = map->item_groups.size / 4 + map->large_item_groups.size / 8;
	for (UINT32 run = 0; run < runs; ++run) {
		const BOOL small = run < map->item_groups.size / 4;
		const BYTE *entry = small ? map->item_groups.at + run * 4 : map->large_item_groups.at + (run - map->item_groups.size / 4) * 8;
		const UINT32 first_item = small ? word_at(entry) : dword_at(entry), group = small ? word_at(entry + 2) : dword_at(entry + 4);
		UINT32 size = 1, first_info;
		if (group < groups) {
			const BOOL small_group = group < small_groups;
			const BYTE *at = small_group ? map->info_groups.at + group * 4 : map->large_info_groups.at + (group - small_groups) * 8;
			size = small_group ? word_at(at) : dword_at(at);
			first_info = small_group ? word_at(at + 2) : dword_at(at + 4);
		} else
			first_info = group - groups;
		if (item < first_item || item - first_item >= size)
			continue;
		const UINT32 info = first_info + (item - first_item);
		if (info >= infos)
			return FALSE;
		const BYTE *at = info < small_infos ? map->infos.at + info * 4 : map->large_infos.at + (info - small_infos) * 8;
		*decision = info < small_infos ? word_at(at) : dword_at(at);
		*first = info < small_infos ? word_at(at + 2) : dword_at(at + 4);
		return TRUE;
	}
	return FALSE;
}

/* The decision info: decisions and qualifier sets are runs in the index table, of qualifier sets and of qualifiers; a qualifier names a
 * distinct qualifier, which holds its type and the offset of its value among the texts after the tables. */
struct decisions {
	struct span decisions, sets, qualifiers, distinct, indices, texts;
};

static BOOL read_decisions(const struct pri *pri, UINT32 section, struct decisions *out)
{
	const struct section *found = section_of(pri, section, "[mrm_decn_info]");
	if (!found)
		return FALSE;
	struct cursor cursor = {found->content, 0, FALSE};
	const WORD distinct = take16(&cursor), qualifiers = take16(&cursor), sets = take16(&cursor), decisions = take16(&cursor);
	const WORD indices = take16(&cursor);
	take16(&cursor);
	out->decisions = take_table(&cursor, decisions, 4);
	out->sets = take_table(&cursor, sets, 4);
	out->qualifiers = take_table(&cursor, qualifiers, 8);
	out->distinct = take_table(&cursor, distinct, 12);
	out->indices = take_table(&cursor, indices, 2);
	out->texts = part(found->content, cursor.at, found->content.size - cursor.at);
	return !cursor.bad;
}

/* An entry of a run in the index table. */
static BOOL run_entry(const struct decisions *table, struct span runs, UINT32 run, UINT32 entry, UINT32 *out)
{
	if (!inside(runs, run * 4, 4))
		return FALSE;
	const UINT32 first = word_at(runs.at + run * 4), count = word_at(runs.at + run * 4 + 2);
	if (entry >= count || !inside(table->indices, (first + entry) * 2, 2))
		return FALSE;
	*out = word_at(table->indices.at + (first + entry) * 2);
	return TRUE;
}

static UINT32 run_length(struct span runs, UINT32 run) { return inside(runs, run * 4, 4) ? word_at(runs.at + run * 4 + 2) : 0; }

/* A language tag and the user's: 0 for the same tag, 1 for the same language with another region or script, -1 for another. */
static int language_match(const WCHAR *tag, const WCHAR *user)
{
	if (CompareStringOrdinal(tag, -1, user, -1, TRUE) == CSTR_EQUAL)
		return 0;
	int tag_length = 0, user_length = 0;
	while (tag[tag_length] && tag[tag_length] != L'-')
		++tag_length;
	while (user[user_length] && user[user_length] != L'-')
		++user_length;
	return CompareStringOrdinal(tag, tag_length, user, user_length, TRUE) == CSTR_EQUAL ? 1 : -1;
}

static const WCHAR *const qualifier_names[PRI_QUALIFIER_TYPES] = {L"Language", L"Contrast", L"Scale", L"HomeRegion", L"TargetSize",
	L"LayoutDirection", L"Theme", L"AlternateForm", L"DXFeatureLevel", L"Configuration", L"DeviceFamily", L"Custom"};

const WCHAR *pri_qualifier_name(UINT32 type) { return type < PRI_QUALIFIER_TYPES ? qualifier_names[type] : L""; }

int pri_qualifier_type(const WCHAR *name, int length)
{
	for (int type = 0; type < PRI_QUALIFIER_TYPES; ++type)
		if (CompareStringOrdinal(qualifier_names[type], -1, name, length, TRUE) == CSTR_EQUAL)
			return type;
	return -1;
}

HRESULT pri_context_languages(struct pri_context *context, const WCHAR *list, int length)
{
	/* Tags apart by semicolons or commas, as QualifierValues["Language"] holds them. */
	UINT32 count = 0;
	for (int at = 0; at < length;) {
		int end = at;
		while (end < length && list[end] != L';' && list[end] != L',')
			++end;
		int start = at, stop = end;
		while (start < stop && list[start] == L' ')
			++start;
		while (stop > start && list[stop - 1] == L' ')
			--stop;
		if (stop > start) {
			if (count == GLOBALIZATION_LANGUAGES || stop - start >= LOCALE_NAME_MAX_LENGTH)
				return E_INVALIDARG;
			memcpy(context->languages[count], list + start, (SIZE_T)(stop - start) * sizeof(WCHAR));
			context->languages[count++][stop - start] = 0;
		}
		at = end + 1;
	}
	context->language_count = count;
	return S_OK;
}

void pri_context_text(const struct pri_context *context, UINT32 type, WCHAR *out, UINT32 capacity)
{
	out[0] = 0;
	if (type != QUALIFIER_LANGUAGE) {
		if (type < PRI_QUALIFIER_TYPES && (UINT32)lstrlenW(context->values[type]) < capacity)
			lstrcpyW(out, context->values[type]);
		return;
	}
	UINT32 used = 0;
	for (UINT32 index = 0; index < context->language_count; ++index) {
		const UINT32 length = (UINT32)lstrlenW(context->languages[index]);
		if (used + length + 2 > capacity)
			break;
		if (used)
			out[used++] = L';';
		memcpy(out + used, context->languages[index], (SIZE_T)length * sizeof(WCHAR));
		used += length;
		out[used] = 0;
	}
}

/* The process's qualifier values: the user's languages, the scale of the system's DPI among the scales apps ship, the user's region, the
 * reading order of the first language, the theme apps are set to, a standard contrast unless high contrast is on, a desktop, and the
 * feature level of Direct3D 11. */
HRESULT pri_context_default(struct pri_context *context)
{
	memset(context, 0, sizeof *context);
	HRESULT result = ui_languages(context->languages, &context->language_count);
	if (FAILED(result))
		return result;
	HIGHCONTRASTW contrast = {sizeof contrast};
	lstrcpyW(context->values[QUALIFIER_CONTRAST],
		SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof contrast, &contrast, 0) && (contrast.dwFlags & HCF_HIGHCONTRASTON) ? L"high" : L"standard");
	const int dpi = (int)GetDpiForSystem();
	static const int scales[] = {100, 125, 150, 200, 250, 300, 400};
	int scale = 100;
	for (UINT32 index = 0; index < ARRAYSIZE(scales); ++index)
		if (dpi * 100 >= scales[index] * 96)
			scale = scales[index];
	wsprintfW(context->values[QUALIFIER_SCALE], L"%d", scale);
	if (!GetUserDefaultGeoName(context->values[QUALIFIER_HOME_REGION], LOCALE_NAME_MAX_LENGTH))
		context->values[QUALIFIER_HOME_REGION][0] = 0;
	DWORD layout = 0;
	const BOOL right_to_left = context->language_count &&
		GetLocaleInfoEx(context->languages[0], LOCALE_IREADINGLAYOUT | LOCALE_RETURN_NUMBER, (WCHAR *)&layout, sizeof layout / sizeof(WCHAR)) && layout == 1;
	lstrcpyW(context->values[QUALIFIER_LAYOUT_DIRECTION], right_to_left ? L"RTL" : L"LTR");
	DWORD light = 1, size = sizeof light;
	if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
			RRF_RT_REG_DWORD, NULL, &light, &size))
		light = 1;
	lstrcpyW(context->values[QUALIFIER_THEME], light ? L"light" : L"dark");
	lstrcpyW(context->values[QUALIFIER_DX_FEATURE_LEVEL], L"DX11");
	lstrcpyW(context->values[QUALIFIER_DEVICE_FAMILY], L"Desktop");
	return S_OK;
}

static UINT32 number_of(const WCHAR *text)
{
	UINT32 value = 0;
	while (*text >= L'0' && *text <= L'9' && value < 100000)
		value = value * 10 + (UINT32)(*text++ - L'0');
	return value;
}

/* The Direct3D level of DX9, DX10, DX11 or DX12. */
static UINT32 feature_level(const WCHAR *text)
{
	return (text[0] == L'D' || text[0] == L'd') && (text[1] == L'X' || text[1] == L'x') ? number_of(text + 2) : 0;
}

/* One qualifier of a set read from the decision info: its type, value and fallback score. */
static BOOL read_qualifier(const struct decisions *table, UINT32 set, UINT32 entry, UINT32 *type, WCHAR *value, UINT32 *score)
{
	UINT32 qualifier, length;
	if (!run_entry(table, table->sets, set, entry, &qualifier) || !inside(table->qualifiers, qualifier * 8, 8))
		return FALSE;
	const BYTE *at = table->qualifiers.at + qualifier * 8;
	const UINT32 distinct = word_at(at);
	*score = word_at(at + 4);
	if (!inside(table->distinct, distinct * 12, 12))
		return FALSE;
	const BYTE *kind = table->distinct.at + distinct * 12;
	*type = word_at(kind + 2);
	if (!name_at(table->texts, dword_at(kind + 8) * 2, FALSE, value, &length))
		return FALSE;
	value[length] = 0;
	return TRUE;
}

/* How a qualifier's value suits a context: -1 when it does not, otherwise how far it is from the best value, 0 being the best. A language
 * ranks by its place in the context's list, its own region first; a scale or a target size suits whatever it is, a larger one before a
 * smaller; a Direct3D level suits up to the context's; a device family of Universal suits any; the rest must be the context's value. */
static int qualifier_distance(const struct pri_context *context, UINT32 type, const WCHAR *value)
{
	switch (type) {
	case QUALIFIER_LANGUAGE:
		for (UINT32 index = 0; index < context->language_count; ++index) {
			const int match = language_match(value, context->languages[index]);
			if (match >= 0)
				return (int)index * 2 + match;
		}
		return -1;
	case QUALIFIER_SCALE:
	case QUALIFIER_TARGET_SIZE: {
		const UINT32 wanted = number_of(context->values[type]), offered = number_of(value);
		if (!wanted)
			return 0;
		return offered >= wanted ? (int)(offered - wanted) : (int)(wanted - offered) * 4 + 1;
	}
	case QUALIFIER_DX_FEATURE_LEVEL: {
		const UINT32 wanted = feature_level(context->values[type]), offered = feature_level(value);
		return offered && offered <= wanted ? (int)(wanted - offered) : -1;
	}
	case QUALIFIER_DEVICE_FAMILY:
		if (CompareStringOrdinal(value, -1, L"Universal", -1, TRUE) == CSTR_EQUAL)
			return 1;
		/* fall through */
	default:
		return type < PRI_QUALIFIER_TYPES && context->values[type][0] &&
			CompareStringOrdinal(value, -1, context->values[type], -1, TRUE) == CSTR_EQUAL ? 0 : -1;
	}
}

/* How well a qualifier set suits a context, lower being better, or -1 when it does not. A qualifier that does not match still suits
 * when it has a fallback score, as the language the app was written in does, but after every set without one; a set with no language
 * ranks after every matching language; the distances of a scale or the like decide between sets of the same language. */
static INT64 suitability(const struct decisions *table, UINT32 set, const struct pri_context *context, BOOL *defaults)
{
	INT64 language = 2 * GLOBALIZATION_LANGUAGES + 2, distance = 0, fallback = 0;
	const UINT32 qualifiers = run_length(table->sets, set);
	*defaults = TRUE;
	for (UINT32 entry = 0; entry < qualifiers; ++entry) {
		UINT32 type, score;
		WCHAR value[MAX_PATH];
		if (!read_qualifier(table, set, entry, &type, value, &score))
			return -1;
		if (!score)
			*defaults = FALSE;
		const int match = qualifier_distance(context, type, value);
		if (match < 0) {
			if (!score)
				return -1;
			fallback = 1;
		} else if (type == QUALIFIER_LANGUAGE) {
			if (match < language)
				language = match;
		} else
			distance += match;
	}
	return fallback << 40 | language << 24 | (distance < 0xffffff ? distance : 0xffffff);
}

/* The text of a candidate value: UTF-16, ASCII or UTF-8, without the terminator it is stored with. */
static HRESULT text_of(struct span value, DWORD type, HSTRING *out)
{
	switch (type) {
	case VALUE_STRING:
	case VALUE_PATH: {
		UINT32 length = value.size / 2;
		while (length && !word_at(value.at + (length - 1) * 2))
			--length;
		WCHAR *text = ALLOC(((SIZE_T)length + 1) * sizeof(WCHAR));
		if (!text)
			return E_OUTOFMEMORY;
		memcpy(text, value.at, (SIZE_T)length * sizeof(WCHAR));
		const HRESULT result = WindowsCreateString(text, length, out);
		FREE(text);
		return result;
	}
	case VALUE_ASCII_STRING:
	case VALUE_UTF8_STRING:
	case VALUE_ASCII_PATH:
	case VALUE_UTF8_PATH: {
		DWORD size = value.size;
		while (size && !value.at[size - 1])
			--size;
		const int length = size ? MultiByteToWideChar(CP_UTF8, 0, (const char *)value.at, (int)size, NULL, 0) : 0;
		if (size && !length)
			return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
		WCHAR *text = ALLOC(((SIZE_T)length + 1) * sizeof(WCHAR));
		if (!text)
			return E_OUTOFMEMORY;
		if (length)
			MultiByteToWideChar(CP_UTF8, 0, (const char *)value.at, (int)size, text, length);
		const HRESULT result = WindowsCreateString(text, (UINT32)length, out);
		FREE(text);
		return result;
	}
	default:
		/* Embedded data is not a string. */
		return TYPE_MISMATCH;
	}
}

/* A candidate's value: kept among the map's strings, or a data item of a data item section. */
static BOOL candidate_value(const struct pri *pri, const struct map *map, UINT32 candidate, struct span *value, DWORD *type)
{
	if (!inside(map->candidates, candidate * 8, 8))
		return FALSE;
	const BYTE *at = map->candidates.at + candidate * 8;
	if (!inside(map->types, at[1] * 8u, 8))
		return FALSE;
	*type = dword_at(map->types.at + at[1] * 8 + 4);
	if (at[0] == 0) {
		*value = part(map->strings, dword_at(at + 4), word_at(at + 2));
		return value->at != NULL || !word_at(at + 2);
	}
	if (at[0] != 1)
		return FALSE;
	const struct section *section = section_of(pri, word_at(at + 6), "[mrm_dataitem] ");
	if (!section)
		return FALSE;
	struct cursor cursor = {section->content, 0, FALSE};
	take32(&cursor);
	const UINT32 strings = take16(&cursor), blobs = take16(&cursor);
	take32(&cursor);
	struct span short_items = take_table(&cursor, strings, 4), long_items = take_table(&cursor, blobs, 8);
	if (cursor.bad)
		return FALSE;
	const struct span data = part(section->content, cursor.at, section->content.size - cursor.at);
	const UINT32 item = word_at(at + 4);
	if (item < strings)
		*value = part(data, word_at(short_items.at + item * 4), word_at(short_items.at + item * 4 + 2));
	else if (item - strings < blobs)
		*value = part(data, dword_at(long_items.at + (item - strings) * 8), dword_at(long_items.at + (item - strings) * 8 + 4));
	else
		return FALSE;
	return value->at != NULL;
}

UINT32 pri_map_count(const struct pri *pri) { return pri->map_count; }
UINT32 pri_primary_map(const struct pri *pri) { return pri->primary; }
const WCHAR *pri_map_name(const struct pri *pri, UINT32 map) { return map < pri->map_count ? pri->maps[map].name : L""; }
const WCHAR *pri_map_unique_name(const struct pri *pri, UINT32 map) { return map < pri->map_count ? pri->maps[map].unique_name : L""; }
BOOL pri_find_map(const struct pri *pri, const WCHAR *name, UINT32 *map) { return map_named(pri, name, map); }
UINT32 pri_item_count(const struct pri *pri, UINT32 map) { return map < pri->map_count ? pri->maps[map].item_count : 0; }

const WCHAR *pri_item_name(const struct pri *pri, struct pri_item item)
{
	if (item.map >= pri->map_count || item.item >= pri->maps[item.map].item_count)
		return L"";
	const WCHAR *name = pri->maps[item.map].item_names[item.item];
	return name ? name : L"";
}

HRESULT pri_find(const struct pri *pri, UINT32 map_index, const WCHAR *name, int length, struct pri_item *out)
{
	if (map_index >= pri->map_count)
		return NOT_IN_MAP;
	const struct map *map = &pri->maps[map_index];
	if (length < 0)
		length = lstrlenW(name);
	if (!length || length >= MAX_PATH || !map->names)
		return NOT_NAMED;
	WCHAR *key = upper_copy(name, (UINT32)length);
	if (!key)
		return E_OUTOFMEMORY;
	HRESULT result = NOT_NAMED;
	for (UINT32 slot = name_hash(key) & (map->name_slots - 1); map->names[slot].name; slot = (slot + 1) & (map->name_slots - 1))
		if (!lstrcmpW(map->names[slot].name, key)) {
			out->map = map_index;
			out->item = map->names[slot].item;
			result = S_OK;
			break;
		}
	FREE(key);
	return result;
}

/* The item's decision and first candidate, with the decision info of its map. */
static BOOL item_decision(const struct pri *pri, struct pri_item item, struct decisions *table, UINT32 *decision, UINT32 *first)
{
	if (item.map >= pri->map_count)
		return FALSE;
	const struct map *map = &pri->maps[item.map];
	return item_info(map, item.item, decision, first) && read_decisions(pri, map->decision_section, table);
}

UINT32 pri_candidate_count(const struct pri *pri, struct pri_item item)
{
	struct decisions table;
	UINT32 decision, first;
	return item_decision(pri, item, &table, &decision, &first) ? run_length(table.decisions, decision) : 0;
}

/* The qualifier set of a candidate. */
static BOOL candidate_set(const struct pri *pri, struct pri_item item, UINT32 candidate, struct decisions *table, UINT32 *set, UINT32 *first)
{
	UINT32 decision;
	return item_decision(pri, item, table, &decision, first) && run_entry(table, table->decisions, decision, candidate, set);
}

HRESULT pri_candidate(const struct pri *pri, struct pri_item item, UINT32 candidate, const struct pri_context *context, struct pri_choice *out)
{
	struct decisions table;
	UINT32 set, first;
	struct span value;
	DWORD type;
	if (!candidate_set(pri, item, candidate, &table, &set, &first) || !candidate_value(pri, &pri->maps[item.map], first + candidate, &value, &type))
		return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
	out->rank = suitability(&table, set, context, &out->is_default);
	out->is_match = out->rank >= 0 && !(out->rank >> 40);
	out->is_match_as_default = out->rank >= 0 && (out->rank >> 40);
	out->kind = type == VALUE_EMBEDDED ? PRI_EMBEDDED : type == VALUE_PATH || type == VALUE_ASCII_PATH || type == VALUE_UTF8_PATH ? PRI_PATH :
		PRI_STRING;
	out->qualifier_count = run_length(table.sets, set);
	return S_OK;
}

HRESULT pri_resolve(const struct pri *pri, struct pri_item item, const struct pri_context *context, UINT32 *candidate)
{
	const UINT32 count = pri_candidate_count(pri, item);
	INT64 best = -1;
	for (UINT32 index = 0; index < count; ++index) {
		struct pri_choice choice;
		const HRESULT result = pri_candidate(pri, item, index, context, &choice);
		if (FAILED(result))
			return result;
		if (choice.rank >= 0 && (best < 0 || choice.rank < best)) {
			best = choice.rank;
			*candidate = index;
		}
	}
	return best < 0 ? NOT_NAMED : S_OK;
}

HRESULT pri_candidate_text(const struct pri *pri, struct pri_item item, UINT32 candidate, HSTRING *out)
{
	struct decisions table;
	UINT32 set, first;
	struct span value;
	DWORD type;
	*out = NULL;
	if (!candidate_set(pri, item, candidate, &table, &set, &first) || !candidate_value(pri, &pri->maps[item.map], first + candidate, &value, &type))
		return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
	return text_of(value, type, out);
}

HRESULT pri_candidate_bytes(const struct pri *pri, struct pri_item item, UINT32 candidate, const BYTE **bytes, UINT32 *size)
{
	struct decisions table;
	UINT32 set, first;
	struct span value;
	DWORD type;
	if (!candidate_set(pri, item, candidate, &table, &set, &first) || !candidate_value(pri, &pri->maps[item.map], first + candidate, &value, &type))
		return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
	*bytes = value.at;
	*size = value.size;
	return S_OK;
}

HRESULT pri_qualifier(const struct pri *pri, struct pri_item item, UINT32 candidate, UINT32 index, const struct pri_context *context,
	struct pri_qualifier *out)
{
	struct decisions table;
	UINT32 set, first, score;
	if (!candidate_set(pri, item, candidate, &table, &set, &first) || !read_qualifier(&table, set, index, &out->type, out->value, &score))
		return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
	const int distance = qualifier_distance(context, out->type, out->value);
	out->is_match = distance >= 0;
	out->is_default = score != 0;
	/* A qualifier that matches scores 1, less the further its value is; a default one that does not, its fallback score in thousandths. */
	out->score = distance >= 0 ? 1.0 / (1.0 + distance / 100.0) : score / 1000.0;
	return S_OK;
}

HRESULT pri_string(struct pri *pri, const WCHAR *map_name, const WCHAR *name, const struct pri_context *context, HSTRING *out)
{
	struct pri_item item;
	UINT32 map, candidate;
	*out = NULL;
	if (!map_named(pri, map_name, &map))
		return NOT_IN_MAP;
	HRESULT result = pri_find(pri, map, name, -1, &item);
	if (SUCCEEDED(result))
		result = pri_resolve(pri, item, context, &candidate);
	return SUCCEEDED(result) ? pri_candidate_text(pri, item, candidate, out) : result;
}
