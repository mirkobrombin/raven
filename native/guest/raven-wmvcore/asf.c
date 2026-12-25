/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The header of an ASF file: objects one after the other, each with an identifier and its size, some with further objects in them. */
#include "wmvcore.h"

enum { OBJECT_HEAD = 24, HEADER_HEAD = 30, LARGEST_HEADER = 16 << 20 };

#define ASF(name, a, b, c, d, e, f, g, h, i, j, k) static const GUID name = {a, b, c, {d, e, f, g, h, i, j, k}}
ASF(asf_header, 0x75b22630, 0x668e, 0x11cf, 0xa6, 0xd9, 0x00, 0xaa, 0x00, 0x62, 0xce, 0x6c);
ASF(asf_content, 0x75b22633, 0x668e, 0x11cf, 0xa6, 0xd9, 0x00, 0xaa, 0x00, 0x62, 0xce, 0x6c);
ASF(asf_file, 0x8cabdca1, 0xa947, 0x11cf, 0x8e, 0xe4, 0x00, 0xc0, 0x0c, 0x20, 0x53, 0x65);
ASF(asf_stream, 0xb7dc0791, 0xa9b7, 0x11cf, 0x8e, 0xe6, 0x00, 0xc0, 0x0c, 0x20, 0x53, 0x65);
ASF(asf_extension, 0x5fbf03b5, 0xa92e, 0x11cf, 0x8e, 0xe3, 0x00, 0xc0, 0x0c, 0x20, 0x53, 0x65);
ASF(asf_codecs, 0x86d15240, 0x311d, 0x11d0, 0xa3, 0xa4, 0x00, 0xa0, 0xc9, 0x03, 0x48, 0xf6);
ASF(asf_scripts, 0x1efb1a30, 0x0b62, 0x11d0, 0xa3, 0x9b, 0x00, 0xa0, 0xc9, 0x03, 0x48, 0xf6);
ASF(asf_markers, 0xf487cd01, 0xa951, 0x11cf, 0x8e, 0xe6, 0x00, 0xc0, 0x0c, 0x20, 0x53, 0x65);
ASF(asf_more_content, 0xd2d0a440, 0xe307, 0x11d2, 0x97, 0xf0, 0x00, 0xa0, 0xc9, 0x5e, 0xa8, 0x50);
ASF(asf_more_stream, 0x14e6a5cb, 0xc672, 0x4332, 0x83, 0x99, 0xa9, 0x69, 0x52, 0x06, 0x5b, 0x5a);
ASF(asf_metadata, 0xc5f8cbea, 0x5baf, 0x4877, 0x84, 0x67, 0xaa, 0x8c, 0x44, 0xfa, 0x4c, 0xca);
ASF(asf_library, 0x44231c94, 0x9498, 0x49d1, 0xa1, 0x41, 0x1d, 0x13, 0x4e, 0x45, 0x70, 0x54);
ASF(asf_encryption, 0x2211b3fb, 0xbd23, 0x11d2, 0xb4, 0xb7, 0x00, 0xa0, 0xc9, 0x55, 0xfc, 0x6e);
ASF(asf_more_encryption, 0x298ae614, 0x2622, 0x4c17, 0xb9, 0x35, 0xda, 0xe0, 0x7e, 0xe9, 0x28, 0x9c);
ASF(asf_audio, 0xf8699e40, 0x5b4d, 0x11cf, 0xa8, 0xfd, 0x00, 0x80, 0x5f, 0x5c, 0x44, 0x2b);
ASF(asf_video, 0xbc19efc0, 0x5b4d, 0x11cf, 0xa8, 0xfd, 0x00, 0x80, 0x5f, 0x5c, 0x44, 0x2b);

/* A walk through bytes of the file; one that leaves them ends there. */
typedef struct {
	const BYTE *at, *end;
	BOOL left;
} walk;

static const BYTE *pass(walk *self, DWORD size)
{
	const BYTE *const here = self->at;
	if ((SIZE_T)(self->end - here) < size) {
		self->left = TRUE;
		self->at = self->end;
		return NULL;
	}
	self->at += size;
	return here;
}

static QWORD number(walk *self, DWORD size)
{
	QWORD value = 0;
	const BYTE *const bytes = pass(self, size);
	if (bytes)
		memcpy(&value, bytes, size);
	return value;
}

static WCHAR *text(walk *self, DWORD size)
{
	const BYTE *const bytes = pass(self, size);
	WCHAR *const made = bytes ? LocalAlloc(LPTR, size + sizeof(WCHAR)) : NULL;
	if (made)
		memcpy(made, bytes, size & ~1u);
	return made;
}

/* One more row for a list that grows by steps of eight. */
static void *one_more(void *list, WORD *count, SIZE_T size)
{
	BYTE *rows = *(void **)list;
	if (*count == 0xffff)
		return NULL;
	if (!(*count % 8)) {
		BYTE *const more = LocalAlloc(LPTR, (*count + 8) * size);
		if (!more)
			return NULL;
		if (rows)
			memcpy(more, rows, *count * size);
		LocalFree(rows);
		*(void **)list = rows = more;
	}
	return rows + (*count)++ * size;
}

HRESULT keep_attribute(header *self, WORD stream, const WCHAR *name, WMT_ATTR_DATATYPE type, const void *value, DWORD length)
{
	attribute *const row = one_more(&self->attributes, &self->attribute_count, sizeof *row);
	if (!row)
		return E_OUTOFMEMORY;
	row->stream = stream;
	row->type = type;
	row->length = length;
	row->name = copy_text(name);
	row->value = LocalAlloc(LPTR, length + sizeof(WCHAR));
	if (!row->name || !row->value) {
		LocalFree(row->name);
		LocalFree(row->value);
		--self->attribute_count;
		return E_OUTOFMEMORY;
	}
	memcpy(row->value, value, length);
	return S_OK;
}

/* A value as the file writes it; truth takes two or four bytes there and four for the program. */
static void keep_value(header *self, WORD stream, const WCHAR *name, WORD kind, const BYTE *value, DWORD length)
{
	static const WMT_ATTR_DATATYPE types[] = {WMT_TYPE_STRING, WMT_TYPE_BINARY, WMT_TYPE_BOOL, WMT_TYPE_DWORD, WMT_TYPE_QWORD, WMT_TYPE_WORD, WMT_TYPE_GUID};
	static const BYTE sizes[] = {0, 0, 2, 4, 8, 2, 16};
	BOOL truth = FALSE;
	if (kind >= ARRAYSIZE(types) || length < sizes[kind])
		return;
	if (types[kind] == WMT_TYPE_BOOL) {
		truth = value[0] || value[1];
		value = (const BYTE *)&truth;
		length = sizeof truth;
	} else if (sizes[kind])
		length = sizes[kind];
	keep_attribute(self, stream, name, types[kind], value, length);
}

static void read_content(header *self, walk *at)
{
	static const WCHAR *const names[] = {L"Title", L"Author", L"Copyright", L"Description", L"Rating"};
	WORD lengths[ARRAYSIZE(names)];
	int index;
	for (index = 0; index < ARRAYSIZE(names); ++index)
		lengths[index] = (WORD)number(at, 2);
	for (index = 0; index < ARRAYSIZE(names); ++index) {
		WCHAR *const value = text(at, lengths[index]);
		if (value && *value)
			keep_attribute(self, 0, names[index], WMT_TYPE_STRING, value, (lstrlenW(value) + 1) * sizeof *value);
		LocalFree(value);
	}
}

static void read_more_content(header *self, walk *at)
{
	WORD count = (WORD)number(at, 2);
	for (; count && !at->left; --count) {
		WCHAR *const name = text(at, (WORD)number(at, 2));
		const WORD kind = (WORD)number(at, 2), length = (WORD)number(at, 2);
		const BYTE *const value = pass(at, length);
		if (name && value)
			keep_value(self, 0, name, kind, value, length);
		LocalFree(name);
	}
}

static void read_metadata(header *self, walk *at, BOOL library)
{
	WORD count = (WORD)number(at, 2);
	for (; count && !at->left; --count) {
		const WORD language = (WORD)number(at, 2), stream = (WORD)number(at, 2) & 0x7f, name_size = (WORD)number(at, 2), kind = (WORD)number(at, 2);
		const DWORD length = (DWORD)number(at, 4);
		WCHAR *const name = text(at, name_size);
		const BYTE *const value = pass(at, length);
		const WORD before = self->attribute_count;
		if (name && value)
			keep_value(self, stream, name, kind, value, length);
		if (library && self->attribute_count > before)
			self->attributes[before].language = language;
		LocalFree(name);
	}
}

static header_stream *stream_row(header *self, WORD number)
{
	DWORD index;
	for (index = 0; index < self->stream_count && self->streams[index].number != number; ++index)
		;
	if (index == self->stream_count) {
		if (index == MOST_STREAMS)
			return NULL;
		self->streams[self->stream_count++].number = number;
	}
	return &self->streams[index];
}

static void read_stream(header *self, walk *at)
{
	const GUID *const kind = (const GUID *)pass(at, sizeof(GUID));
	header_stream *row;
	const BYTE *format;
	DWORD size;
	WORD flags;
	pass(at, sizeof(GUID) + sizeof(QWORD));
	size = (DWORD)number(at, 4);
	pass(at, 4);
	flags = (WORD)number(at, 2);
	pass(at, 4);
	format = pass(at, size);
	if (!kind || !format || (!same(kind, &asf_audio) && !same(kind, &asf_video)))
		return;
	if (flags & 0x8000)
		self->protected_content = TRUE;
	if (!(row = stream_row(self, flags & 0x7f)) || row->format)
		return;
	row->video = same(kind, &asf_video);
	/* A picture's format comes after the size of its window. */
	if (row->video) {
		if (size < 11 + sizeof(BITMAPINFOHEADER))
			return;
		format += 11;
		size -= 11;
	} else if (size < sizeof(WAVEFORMATEX))
		return;
	if ((row->format = LocalAlloc(LMEM_FIXED, size))) {
		memcpy(row->format, format, size);
		row->size = size;
	}
}

static void read_objects(header *self, walk *at);

static void read_more_stream(header *self, walk *at)
{
	header_stream *row;
	DWORD rate;
	WORD names, extensions;
	pass(at, 16);
	rate = (DWORD)number(at, 4);
	pass(at, 28);
	if ((row = stream_row(self, (WORD)number(at, 2) & 0x7f)))
		row->bits_per_second = rate;
	pass(at, 10);
	names = (WORD)number(at, 2);
	extensions = (WORD)number(at, 2);
	for (; names && !at->left; --names) {
		pass(at, 2);
		pass(at, (WORD)number(at, 2));
	}
	for (; extensions && !at->left; --extensions) {
		pass(at, 18);
		pass(at, (DWORD)number(at, 4));
	}
	if (!at->left)
		read_objects(self, at);
}

static void read_codecs(header *self, walk *at)
{
	DWORD count;
	pass(at, 16);
	for (count = (DWORD)number(at, 4); count && !at->left; --count) {
		const WORD kind = (WORD)number(at, 2);
		WCHAR *const name = text(at, (WORD)number(at, 2) * 2), *const description = text(at, (WORD)number(at, 2) * 2);
		const WORD size = (WORD)number(at, 2);
		const BYTE *const data = pass(at, size);
		codec *const row = name && description && data ? one_more(&self->codecs, &self->codec_count, sizeof *row) : NULL;
		if (row && (row->data = LocalAlloc(LMEM_FIXED, size + 1))) {
			memcpy(row->data, data, size);
			row->size = size;
			row->type = kind == 1 ? WMT_CODECINFO_VIDEO : kind == 2 ? WMT_CODECINFO_AUDIO : WMT_CODECINFO_UNKNOWN;
			row->name = name;
			row->description = description;
			continue;
		}
		if (row)
			--self->codec_count;
		LocalFree(name);
		LocalFree(description);
	}
}

static void read_markers(header *self, walk *at)
{
	DWORD count;
	pass(at, 16);
	count = (DWORD)number(at, 4);
	pass(at, 2);
	pass(at, (WORD)number(at, 2));
	for (; count && !at->left; --count) {
		QWORD time;
		WCHAR *name;
		mark *row;
		pass(at, 8);
		time = number(at, 8);
		pass(at, 10);
		name = text(at, (DWORD)number(at, 4) * 2);
		if (name && (row = one_more(&self->markers, &self->marker_count, sizeof *row))) {
			row->time = time;
			row->name = name;
		} else
			LocalFree(name);
	}
}

static void read_scripts(header *self, walk *at)
{
	WCHAR **kinds;
	WORD count, kind_count, index;
	pass(at, 16);
	count = (WORD)number(at, 2);
	kind_count = (WORD)number(at, 2);
	if (!(kinds = LocalAlloc(LPTR, (kind_count + 1) * sizeof *kinds)))
		return;
	for (index = 0; index < kind_count; ++index)
		kinds[index] = text(at, (WORD)number(at, 2) * 2);
	for (; count && !at->left; --count) {
		const QWORD time = number(at, 4) * 10000;
		const WORD kind = (WORD)number(at, 2);
		WCHAR *const name = text(at, (WORD)number(at, 2) * 2);
		mark *const row = name && kind < kind_count && kinds[kind] ? one_more(&self->scripts, &self->script_count, sizeof *row) : NULL;
		if (row) {
			row->time = time;
			row->name = name;
			row->kind = copy_text(kinds[kind]);
		} else
			LocalFree(name);
	}
	for (index = 0; index < kind_count; ++index)
		LocalFree(kinds[index]);
	LocalFree(kinds);
}

static void read_file(header *self, walk *at)
{
	QWORD plays, lead;
	pass(at, 40);
	plays = number(at, 8);
	pass(at, 8);
	lead = number(at, 8) * 10000;
	pass(at, 8);
	self->largest_packet = (DWORD)number(at, 4);
	self->duration = plays > lead ? plays - lead : 0;
}
