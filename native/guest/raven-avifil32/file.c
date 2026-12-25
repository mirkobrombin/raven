/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* AVI and WAV files. A file keeps the place of every chunk of its streams; what is written goes after the last chunk, and the headers and the
   index are written when the last user lets the file go. */
#include <initguid.h>
#include "avi.h"
#include <aviriff.h>

#define STREAMS 32
#define HEADER_STEP 2048
#define CHUNK 8
#define FCC(a, b, c, d) MAKEFOURCC(a, b, c, d)

typedef struct {
	ULONGLONG offset;
	DWORD size, flags;
	LONG first;
} entry;

/* Bytes under a name, as the header lists hold them. */
typedef struct {
	DWORD id;
	LONG size;
	BYTE *bytes;
} block;

typedef struct {
	block *items;
	UINT count;
} blocks;

typedef struct file file;

typedef struct {
	IAVIStream face;
	LONG references;
	file *owner;
	AVISTREAMINFOW info;
	BYTE *format;
	LONG format_size;
	blocks extra;
	entry *entries;
	UINT count, room;
	LONG samples;
} stream;

struct file {
	IAVIFile face;
	IPersistFile saved;
	LONG references;
	CRITICAL_SECTION guard;
	HANDLE handle;
	WCHAR path[MAX_PATH];
	BOOL wave, writable, changed;
	DWORD flags, frame_time;
	stream *streams[STREAMS];
	UINT count;
	blocks extra;
	/* Where the chunks begin and where the next one goes. */
	ULONGLONG data, end;
};

#define FILE_OF(face) ((file *)(face))
#define STREAM_OF(face) ((stream *)(face))

/* ---- Bytes of the file ---- */

static BOOL read_at(file *self, ULONGLONG offset, void *bytes, DWORD size)
{
	LARGE_INTEGER place;
	DWORD done;
	place.QuadPart = (LONGLONG)offset;
	return SetFilePointerEx(self->handle, place, NULL, FILE_BEGIN) && ReadFile(self->handle, bytes, size, &done, NULL) && done == size;
}

static BOOL write_at(file *self, ULONGLONG offset, const void *bytes, DWORD size)
{
	LARGE_INTEGER place;
	DWORD done;
	place.QuadPart = (LONGLONG)offset;
	return SetFilePointerEx(self->handle, place, NULL, FILE_BEGIN) && WriteFile(self->handle, bytes, size, &done, NULL) && done == size;
}

static HRESULT put_block(blocks *list, DWORD id, const void *bytes, LONG size)
{
	block *items;
	BYTE *copy;
	UINT index;
	if (!bytes || size < 0)
		return AVIERR_BADPARAM;
	for (index = 0; index < list->count && list->items[index].id != id; ++index)
		;
	if (!(copy = grab(size ? size : 1)))
		return AVIERR_MEMORY;
	CopyMemory(copy, bytes, size);
	if (index == list->count) {
		if (!(items = regrab(list->items, (index + 1) * sizeof *items))) {
			drop(copy);
			return AVIERR_MEMORY;
		}
		list->items = items;
		++list->count;
	}
	drop(list->items[index].bytes);
	list->items[index].id = id;
	list->items[index].bytes = copy;
	list->items[index].size = size;
	return AVIERR_OK;
}

static HRESULT get_block(const blocks *list, DWORD id, void *bytes, LONG *size)
{
	for (UINT index = 0; index < list->count; ++index) {
		const block *const item = &list->items[index];
		if (item->id != id)
			continue;
		const LONG room = *size;
		*size = item->size;
		if (!bytes)
			return AVIERR_OK;
		CopyMemory(bytes, item->bytes, at_most(room, item->size));
		return room < item->size ? AVIERR_BUFFERTOOSMALL : AVIERR_OK;
	}
	*size = 0;
	return AVIERR_NODATA;
}

static void drop_blocks(blocks *list)
{
	for (UINT index = 0; index < list->count; ++index)
		drop(list->items[index].bytes);
	drop(list->items);
	list->items = NULL;
	list->count = 0;
}

static BOOL add_entry(stream *self, ULONGLONG offset, DWORD size, DWORD flags)
{
	if (self->count == self->room) {
		const UINT room = self->room ? 2 * self->room : 256;
		entry *const entries = regrab(self->entries, room * sizeof *entries);
		if (!entries)
			return FALSE;
		self->entries = entries;
		self->room = room;
	}
	self->entries[self->count].offset = offset;
	self->entries[self->count].size = size;
	self->entries[self->count].flags = flags;
	self->entries[self->count++].first = self->samples;
	self->samples += self->info.dwSampleSize ? size / self->info.dwSampleSize : 1;
	self->info.dwLength = self->samples;
	if (size > self->info.dwSuggestedBufferSize)
		self->info.dwSuggestedBufferSize = size;
	return TRUE;
}

/* ---- Reading what a file holds ---- */

static stream *new_stream(file *self);

static BYTE *load(file *self, ULONGLONG offset, DWORD size)
{
	BYTE *const bytes = size < 0x4000000 ? grab(size + 1) : NULL;
	if (bytes && read_at(self, offset, bytes, size))
		return bytes;
	drop(bytes);
	return NULL;
}

static HRESULT read_stream(file *self, ULONGLONG at, ULONGLONG end, BYTE **index, DWORD *index_size)
{
	stream *const made = new_stream(self);
	if (!made)
		return AVIERR_MEMORY;
	while (at + CHUNK <= end) {
		DWORD head[2];
		BYTE *bytes;
		if (!read_at(self, at, head, sizeof head))
			break;
		at += CHUNK;
		if (!(bytes = load(self, at, head[1])))
			return AVIERR_FILEREAD;
		if (head[0] == ckidSTREAMHEADER) {
			AVISTREAMHEADER header;
			ZeroMemory(&header, sizeof header);
			CopyMemory(&header.fccType, bytes, at_most(head[1], sizeof header - CHUNK));
			made->info.fccType = header.fccType;
			made->info.fccHandler = header.fccHandler;
			made->info.dwFlags = header.dwFlags;
			made->info.wPriority = header.wPriority;
			made->info.wLanguage = header.wLanguage;
			made->info.dwInitialFrames = header.dwInitialFrames;
			made->info.dwScale = header.dwScale ? header.dwScale : 1;
			made->info.dwRate = header.dwRate ? header.dwRate : 1;
			made->info.dwStart = header.dwStart;
			made->info.dwSuggestedBufferSize = header.dwSuggestedBufferSize;
			made->info.dwQuality = header.dwQuality;
			made->info.dwSampleSize = header.dwSampleSize;
			SetRect(&made->info.rcFrame, header.rcFrame.left, header.rcFrame.top, header.rcFrame.right, header.rcFrame.bottom);
		} else if (head[0] == ckidSTREAMFORMAT) {
			made->format = bytes;
			made->format_size = head[1];
			bytes = NULL;
		} else if (head[0] == ckidSTREAMNAME) {
			MultiByteToWideChar(CP_ACP, 0, (const char *)bytes, -1, made->info.szName, ARRAYSIZE(made->info.szName) - 1);
		} else if (head[0] == FCC('i', 'n', 'd', 'x')) {
			*index = bytes;
			*index_size = head[1];
			bytes = NULL;
		} else if (head[0] != FCC('J', 'U', 'N', 'K')) {
			put_block(&made->extra, head[0], bytes, head[1]);
		}
		drop(bytes);
		at += (ULONGLONG)head[1] + (head[1] & 1);
	}
	if (made->info.fccType == streamtypeVIDEO && made->format && IsRectEmpty(&made->info.rcFrame))
		SetRect(&made->info.rcFrame, 0, 0, ((BITMAPINFOHEADER *)made->format)->biWidth, positive(((BITMAPINFOHEADER *)made->format)->biHeight));
	return AVIERR_OK;
}

/* The indexes of files past two gigabytes: one that says where the others are, and those with a place and a size for each chunk. */
static void read_standard(file *self, stream *to, const BYTE *bytes, DWORD size)
{
	const DWORD *const head = (const DWORD *)bytes;
	DWORD count;
	ULONGLONG base;
	if (size < 24 || LOWORD(head[0]) != 2)
		return;
	count = head[1];
	base = *(const UNALIGNED ULONGLONG *)(bytes + 12);
	for (DWORD index = 0; index < count && 24 + 8 * index + 8 <= size; ++index) {
		const DWORD *const item = head + 6 + 2 * index;
		add_entry(to, base + item[0], item[1] & 0x7FFFFFFF, item[1] >> 31 ? 0 : AVIIF_KEYFRAME);
	}
}

static void read_super(file *self, stream *to, const BYTE *bytes, DWORD size)
{
	const DWORD *const head = (const DWORD *)bytes;
	if (size < 24)
		return;
	/* The kind is in the fourth byte: a list of indexes, or the index itself. */
	if (bytes[3]) {
		read_standard(self, to, bytes, size);
		return;
	}
	for (DWORD index = 0; index < head[1] && 24 + 16 * index + 16 <= size; ++index) {
		const BYTE *const item = bytes + 24 + 16 * index;
		const DWORD length = *(const DWORD *)(item + 8);
		BYTE *const part = length > CHUNK ? load(self, *(const UNALIGNED ULONGLONG *)item, length) : NULL;
		if (part)
			read_standard(self, to, part + CHUNK, length - CHUNK);
		drop(part);
	}
}

static int digit(char character) { return character >= '0' && character <= '9' ? character - '0' : 99; }

static stream *stream_of_chunk(file *self, DWORD id)
{
	const UINT number = digit(LOBYTE(id)) * 10 + digit(HIBYTE(LOWORD(id)));
	return number < self->count ? self->streams[number] : NULL;
}

/* The chunks one after the other, for a file whose index is missing. Pictures as they are stand alone; the others may need those before. */
static void scan(file *self, ULONGLONG at, ULONGLONG end)
{
	while (at + CHUNK <= end) {
		DWORD head[2];
		stream *to;
		if (!read_at(self, at, head, sizeof head))
			break;
		if (head[0] == FOURCC_LIST) {
			at += CHUNK + 4;
			continue;
		}
		if ((to = stream_of_chunk(self, head[0])) && at + CHUNK + head[1] <= end)
			add_entry(to, at + CHUNK, head[1], to->info.fccType == streamtypeVIDEO && to->count && HIWORD(head[0]) != MAKEWORD('d', 'b') ? 0 : AVIIF_KEYFRAME);
		at += CHUNK + (ULONGLONG)head[1] + (head[1] & 1);
	}
}

/* The offsets of the old index are from the list of chunks in most files, and from the start of the file in some. */
static void read_index(file *self, const BYTE *bytes, DWORD size, ULONGLONG list)
{
	const struct _avioldindex_entry *const items = (const struct _avioldindex_entry *)bytes;
	const DWORD count = size / sizeof *items;
	ULONGLONG base = list;
	DWORD id;
	for (DWORD index = 0; index < count; ++index)
		if (stream_of_chunk(self, items[index].dwChunkId)) {
			if (!read_at(self, list + items[index].dwOffset, &id, sizeof id) || id != items[index].dwChunkId)
				base = 0;
			break;
		}
	for (DWORD index = 0; index < count; ++index) {
		stream *const to = stream_of_chunk(self, items[index].dwChunkId);
		if (to && !(items[index].dwFlags & AVIIF_LIST))
			add_entry(to, base + items[index].dwOffset + CHUNK, items[index].dwSize, items[index].dwFlags & AVIIF_KEYFRAME);
	}
}

static HRESULT read_headers(file *self, ULONGLONG at, ULONGLONG end, BYTE **super, DWORD *super_size)
{
	HRESULT status = AVIERR_OK;
	while (at + CHUNK <= end && status == AVIERR_OK) {
		DWORD head[3];
		if (!read_at(self, at, head, sizeof head))
			break;
		if (head[0] == FOURCC_LIST && head[2] == listtypeSTREAMHEADER) {
			if (self->count >= STREAMS)
				return AVIERR_BADFORMAT;
			status = read_stream(self, at + 12, at + CHUNK + head[1], &super[self->count], &super_size[self->count]);
		} else if (head[0] == ckidAVIMAINHDR) {
			DWORD header[14] = {0};
			if (!read_at(self, at + CHUNK, header, at_most(head[1], sizeof header)))
				return AVIERR_FILEREAD;
			self->frame_time = header[0];
			self->flags = header[3];
		} else if (head[0] != FOURCC_LIST && head[0] != FCC('J', 'U', 'N', 'K')) {
			BYTE *const bytes = load(self, at + CHUNK, head[1]);
			if (bytes)
				put_block(&self->extra, head[0], bytes, head[1]);
			drop(bytes);
		}
		at += CHUNK + (ULONGLONG)head[1] + (head[1] & 1);
	}
	return status;
}

static HRESULT read_avi(file *self, ULONGLONG size)
{
	BYTE *super[STREAMS + 1] = {0};
	DWORD super_size[STREAMS + 1] = {0};
	ULONGLONG at = 12, list = 0, list_end = 0;
	HRESULT status = AVIERR_OK;
	BOOL indexed = FALSE;
	while (at + CHUNK <= size && status == AVIERR_OK) {
		DWORD head[3];
		if (!read_at(self, at, head, sizeof head))
			break;
		if (head[0] == FOURCC_RIFF) {
			at += 12;
			continue;
		}
		if (head[0] == FOURCC_LIST && head[2] == listtypeAVIHEADER) {
			status = read_headers(self, at + 12, at + CHUNK + head[1], super, super_size);
			for (UINT index = 0; index < self->count; ++index)
				if (super[index]) {
					read_super(self, self->streams[index], super[index], super_size[index]);
					indexed |= self->streams[index]->count != 0;
				}
		} else if (head[0] == FOURCC_LIST && head[2] == listtypeAVIMOVIE) {
			/* A recording that was cut off has no size there. */
			const ULONGLONG end = head[1] ? min(size, at + CHUNK + head[1]) : size;
			if (!list) {
				list = at + CHUNK;
				list_end = end;
			}
			if (!head[1])
				break;
		} else if (head[0] == ckidAVINEWINDEX && list && !indexed) {
			BYTE *const bytes = load(self, at + CHUNK, (DWORD)min(head[1], size - at - CHUNK));
			if (bytes) {
				read_index(self, bytes, (DWORD)min(head[1], size - at - CHUNK), list);
				indexed = TRUE;
			}
			drop(bytes);
		} else if (head[0] != FOURCC_LIST && head[0] != FCC('J', 'U', 'N', 'K') && at < 0x7FFFFFFF && head[1] < 0x100000) {
			BYTE *const bytes = load(self, at + CHUNK, head[1]);
			if (bytes)
				put_block(&self->extra, head[0], bytes, head[1]);
			drop(bytes);
		}
		at += CHUNK + (ULONGLONG)head[1] + (head[1] & 1);
	}
	for (UINT index = 0; index < self->count; ++index)
		drop(super[index]);
	if (status != AVIERR_OK)
		return status;
	if (!self->count)
		return AVIERR_BADFORMAT;
	if (!indexed && list)
		scan(self, list + 4, list_end);
	/* More chunks go over the index, which is written again. */
	self->data = list ? list - CHUNK : 0;
	self->end = list ? list_end : 0;
	return AVIERR_OK;
}

static HRESULT read_wave(file *self, ULONGLONG size)
{
	stream *const made = new_stream(self);
	if (!made)
		return AVIERR_MEMORY;
	made->info.fccType = streamtypeAUDIO;
	for (ULONGLONG at = 12; at + CHUNK <= size;) {
		DWORD head[2];
		if (!read_at(self, at, head, sizeof head))
			break;
		if (head[0] == FCC('f', 'm', 't', ' ') && !made->format && head[1] >= sizeof(PCMWAVEFORMAT) - 2) {
			const WAVEFORMATEX *format;
			if (!(made->format = load(self, at + CHUNK, head[1])))
				return AVIERR_FILEREAD;
			format = (const WAVEFORMATEX *)made->format;
			made->format_size = head[1];
			made->info.dwSampleSize = made->info.dwScale = format->nBlockAlign ? format->nBlockAlign : 1;
			made->info.dwRate = format->nAvgBytesPerSec;
		} else if (head[0] == FCC('d', 'a', 't', 'a') && made->format && !made->count) {
			const DWORD length = (DWORD)min(head[1], size - at - CHUNK);
			self->data = at;
			self->end = at + CHUNK + length;
			add_entry(made, at + CHUNK, length, AVIIF_KEYFRAME);
			made->info.dwSuggestedBufferSize = made->info.dwRate;
		}
		at += CHUNK + (ULONGLONG)head[1] + (head[1] & 1);
	}
	return made->format && self->data ? AVIERR_OK : AVIERR_BADFORMAT;
}

/* ---- Writing the headers and the index ---- */

typedef struct {
	BYTE *bytes;
	DWORD size, room;
	BOOL failed;
} text;

static DWORD append(text *to, const void *bytes, DWORD size)
{
	const DWORD at = to->size;
	if (to->size + size > to->room) {
		BYTE *const grown = regrab(to->bytes, to->room = 2 * (to->size + size) + 1024);
		if (!grown) {
			to->failed = TRUE;
			return at;
		}
		to->bytes = grown;
	}
	if (!to->failed && bytes)
		CopyMemory(to->bytes + at, bytes, size);
	to->size += size;
	return at;
}

static void chunk(text *to, DWORD id, const void *bytes, DWORD size)
{
	const DWORD head[2] = {id, size};
	append(to, head, sizeof head);
	append(to, bytes, size);
	if (size & 1)
		append(to, "", 1);
}

static DWORD open_list(text *to, DWORD id, DWORD kind)
{
	const DWORD head[3] = {id, 0, kind};
	return append(to, head, sizeof head);
}

static void close_list(text *to, DWORD at)
{
	if (!to->failed)
		*(DWORD *)(to->bytes + at + 4) = to->size - at - CHUNK;
}

static void put_stream(text *to, const stream *self)
{
	AVISTREAMHEADER header;
	const DWORD list = open_list(to, FOURCC_LIST, listtypeSTREAMHEADER);
	ZeroMemory(&header, sizeof header);
	header.fccType = self->info.fccType;
	header.fccHandler = self->info.fccHandler;
	header.dwFlags = self->info.dwFlags;
	header.wPriority = self->info.wPriority;
	header.wLanguage = self->info.wLanguage;
	header.dwInitialFrames = self->info.dwInitialFrames;
	header.dwScale = self->info.dwScale;
	header.dwRate = self->info.dwRate;
	header.dwStart = self->info.dwStart;
	header.dwLength = self->samples;
	header.dwSuggestedBufferSize = self->info.dwSuggestedBufferSize;
	header.dwQuality = self->info.dwQuality;
	header.dwSampleSize = self->info.dwSampleSize;
	header.rcFrame.left = (short)self->info.rcFrame.left;
	header.rcFrame.top = (short)self->info.rcFrame.top;
	header.rcFrame.right = (short)self->info.rcFrame.right;
	header.rcFrame.bottom = (short)self->info.rcFrame.bottom;
	chunk(to, ckidSTREAMHEADER, &header.fccType, sizeof header - CHUNK);
	chunk(to, ckidSTREAMFORMAT, self->format, self->format_size);
	for (UINT index = 0; index < self->extra.count; ++index)
		chunk(to, self->extra.items[index].id, self->extra.items[index].bytes, self->extra.items[index].size);
	if (*self->info.szName) {
		char name[ARRAYSIZE(self->info.szName) * 3];
		const int size = WideCharToMultiByte(CP_ACP, 0, self->info.szName, -1, name, sizeof name, NULL, NULL);
		chunk(to, ckidSTREAMNAME, name, size);
	}
	close_list(to, list);
}

static void describe(file *self, AVIFILEINFOW *info);

static void put_headers(text *to, file *self)
{
	AVIFILEINFOW info;
	DWORD header[14] = {0}, list;
	const stream *video = NULL;
	describe(self, &info);
	for (UINT index = 0; index < self->count && !video; ++index)
		if (self->streams[index]->info.fccType == streamtypeVIDEO)
			video = self->streams[index];
	header[0] = video ? MulDiv(1000000, video->info.dwScale, video->info.dwRate) : self->frame_time;
	header[1] = info.dwMaxBytesPerSec;
	header[3] = (self->flags & ~(DWORD)AVIF_MUSTUSEINDEX) | AVIF_HASINDEX;
	header[4] = video ? video->samples : self->count ? self->streams[0]->samples : 0;
	header[6] = self->count;
	header[7] = info.dwSuggestedBufferSize;
	header[8] = info.dwWidth;
	header[9] = info.dwHeight;
	open_list(to, FOURCC_RIFF, formtypeAVI);
	list = open_list(to, FOURCC_LIST, listtypeAVIHEADER);
	chunk(to, ckidAVIMAINHDR, header, sizeof header);
	for (UINT index = 0; index < self->count; ++index)
		put_stream(to, self->streams[index]);
	for (UINT index = 0; index < self->extra.count; ++index)
		chunk(to, self->extra.items[index].id, self->extra.items[index].bytes, self->extra.items[index].size);
	close_list(to, list);
}

static DWORD chunk_id(const stream *self)
{
	UINT number = 0;
	WORD kind = MAKEWORD('w', 'b');
	while (self->owner->streams[number] != self)
		++number;
	if (self->info.fccType == streamtypeVIDEO)
		kind = self->format && ((const BITMAPINFOHEADER *)self->format)->biCompression == BI_RGB ? MAKEWORD('d', 'b') : MAKEWORD('d', 'c');
	else if (self->info.fccType == streamtypeTEXT)
		kind = MAKEWORD('t', 'x');
	return MAKELONG(MAKEWORD('0' + number / 10, '0' + number % 10), kind);
}

/* The entries of all streams in the order of their chunks. */
static void put_index(text *to, file *self)
{
	UINT next[STREAMS] = {0};
	const ULONGLONG base = self->data + CHUNK;
	const DWORD head[2] = {ckidAVINEWINDEX, 0}, at = append(to, head, sizeof head);
	for (;;) {
		struct _avioldindex_entry item;
		const entry *best = NULL;
		UINT which = 0;
		for (UINT index = 0; index < self->count; ++index) {
			const stream *const one = self->streams[index];
			if (next[index] < one->count && (!best || one->entries[next[index]].offset < best->offset)) {
				best = &one->entries[next[index]];
				which = index;
			}
		}
		if (!best)
			break;
		++next[which];
		item.dwChunkId = chunk_id(self->streams[which]);
		item.dwFlags = best->flags;
		item.dwOffset = (DWORD)(best->offset - CHUNK - base);
		item.dwSize = best->size;
		append(to, &item, sizeof item);
	}
	close_list(to, at);
}

/* Where the chunks begin: after the headers as they are now, with room for them to change. */
static HRESULT begin_data(file *self)
{
	text headers = {0};
	DWORD list[3] = {FOURCC_LIST, 4, listtypeAVIMOVIE};
	if (self->data)
		return AVIERR_OK;
	if (self->wave) {
		list[0] = FCC('d', 'a', 't', 'a');
		self->data = 12 + CHUNK + self->streams[0]->format_size + (self->streams[0]->format_size & 1);
		self->end = self->data + CHUNK;
		return write_at(self, self->data, list, CHUNK) ? AVIERR_OK : AVIERR_FILEWRITE;
	}
	put_headers(&headers, self);
	drop(headers.bytes);
	if (headers.failed)
		return AVIERR_MEMORY;
	self->data = (headers.size + 12 + HEADER_STEP) / HEADER_STEP * HEADER_STEP + HEADER_STEP - 12;
	self->end = self->data + 12;
	return write_at(self, self->data, list, sizeof list) ? AVIERR_OK : AVIERR_FILEWRITE;
}

static HRESULT finish(file *self)
{
	text headers = {0}, index = {0};
	DWORD size;
	HRESULT status;
	if (!self->changed || !self->writable)
		return AVIERR_OK;
	if (self->wave && (!self->count || !self->streams[0]->format))
		return AVIERR_OK;
	if ((status = begin_data(self)) != AVIERR_OK)
		return status;
	if (self->end & 1)
		write_at(self, self->end++, "", 1);
	if (self->wave) {
		const stream *const only = self->streams[0];
		open_list(&headers, FOURCC_RIFF, FCC('W', 'A', 'V', 'E'));
		chunk(&headers, FCC('f', 'm', 't', ' '), only->format, only->format_size);
		size = only->samples * only->info.dwSampleSize;
	} else {
		put_headers(&headers, self);
		put_index(&index, self);
		/* What is left before the chunks is passed over. */
		if (headers.size != self->data) {
			const DWORD left[2] = {FCC('J', 'U', 'N', 'K'), (DWORD)(self->data - headers.size - CHUNK)};
			if (headers.size + CHUNK > self->data)
				status = AVIERR_BADSIZE;
			else
				append(&headers, left, sizeof left);
		}
		size = (DWORD)(self->end - self->data - CHUNK);
	}
	if (headers.failed || index.failed)
		status = AVIERR_MEMORY;
	if (status == AVIERR_OK) {
		LARGE_INTEGER end;
		*(DWORD *)(headers.bytes + 4) = (DWORD)(self->end + index.size - CHUNK);
		end.QuadPart = (LONGLONG)(self->end + index.size);
		if (!write_at(self, 0, headers.bytes, headers.size) || !write_at(self, self->data + 4, &size, sizeof size) ||
			(index.size && !write_at(self, self->end, index.bytes, index.size)) || !SetFilePointerEx(self->handle, end, NULL, FILE_BEGIN) ||
			!SetEndOfFile(self->handle))
			status = AVIERR_FILEWRITE;
		else
			self->changed = FALSE;
	}
	drop(headers.bytes);
	drop(index.bytes);
	return status;
}

/* ---- The stream ---- */

static HRESULT WINAPI stream_query(IAVIStream *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IAVIStream))
		return E_NOINTERFACE;
	IAVIStream_AddRef(face);
	*out = face;
	return S_OK;
}

/* The file lives as long as any of its streams is held. */
static ULONG WINAPI stream_reference(IAVIStream *face)
{
	const LONG now = InterlockedIncrement(&STREAM_OF(face)->references);
	if (now == 1)
		IAVIFile_AddRef(&STREAM_OF(face)->owner->face);
	return now;
}

static ULONG WINAPI stream_release(IAVIStream *face)
{
	const LONG left = InterlockedDecrement(&STREAM_OF(face)->references);
	if (!left)
		IAVIFile_Release(&STREAM_OF(face)->owner->face);
	return left;
}

static HRESULT WINAPI stream_create(IAVIStream *face, LPARAM one, LPARAM other) { return AVIERR_UNSUPPORTED; }

static HRESULT WINAPI stream_info(IAVIStream *face, AVISTREAMINFOW *info, LONG size)
{
	if (!info || size < 0)
		return AVIERR_BADPARAM;
	CopyMemory(info, &STREAM_OF(face)->info, at_most(size, sizeof *info));
	return size < (LONG)sizeof *info ? AVIERR_BUFFERTOOSMALL : AVIERR_OK;
}

/* The chunk that holds a sample, counted from the start of the stream's own data. */
static UINT chunk_of(const stream *self, LONG sample)
{
	UINT low = 0, high = self->count;
	while (high - low > 1) {
		const UINT middle = (low + high) / 2;
		if (self->entries[middle].first <= sample)
			low = middle;
		else
			high = middle;
	}
	return low;
}

static LONG samples_of(const stream *self, UINT index)
{
	return (index + 1 < self->count ? self->entries[index + 1].first : self->samples) - self->entries[index].first;
}

static LONG answer_find(const stream *self, UINT index, LONG sample, LONG flags)
{
	switch (flags & FIND_RET) {
	case FIND_LENGTH:
		return samples_of(self, index);
	case FIND_OFFSET:
		return (LONG)self->entries[index].offset;
	case FIND_SIZE:
		return self->entries[index].size;
	case FIND_INDEX:
		return index;
	}
	return sample + self->info.dwStart;
}

static LONG WINAPI stream_find(IAVIStream *face, LONG position, LONG flags)
{
	const stream *const self = STREAM_OF(face);
	const BOOL forward = (flags & FIND_NEXT) != 0, key = (flags & FIND_KEY) != 0;
	LONG sample = position - (LONG)self->info.dwStart;
	UINT index;
	if (flags & FIND_FROM_START)
		sample = 0;
	if (!self->count)
		return -1;
	if (flags & FIND_FORMAT)
		return forward && sample > 0 ? -1 : answer_find(self, 0, 0, flags);
	if (sample >= self->samples) {
		if (forward || (flags & FIND_FROM_START))
			return -1;
		sample = self->samples - 1;
	}
	if (sample < 0) {
		if (!forward)
			return -1;
		sample = 0;
	}
	/* Samples of one size are all alike. */
	index = chunk_of(self, sample);
	if (self->info.dwSampleSize)
		return answer_find(self, index, sample, flags);
	for (;;) {
		if (key ? (self->entries[index].flags & AVIIF_KEYFRAME) != 0 : self->entries[index].size != 0)
			return answer_find(self, index, self->entries[index].first, flags);
		if (forward || (flags & FIND_FROM_START)) {
			if (++index == self->count)
				return -1;
		} else if (!index--)
			return -1;
	}
}

static HRESULT WINAPI stream_read_format(IAVIStream *face, LONG position, void *format, LONG *size)
{
	const stream *const self = STREAM_OF(face);
	LONG room;
	if (!size)
		return AVIERR_BADPARAM;
	room = *size;
	*size = self->format_size;
	if (!format)
		return AVIERR_OK;
	CopyMemory(format, self->format, at_most(room, self->format_size));
	return room < self->format_size ? AVIERR_BUFFERTOOSMALL : AVIERR_OK;
}

static HRESULT WINAPI stream_set_format(IAVIStream *face, LONG position, void *format, LONG size)
{
	stream *const self = STREAM_OF(face);
	file *const owner = self->owner;
	BYTE *copy;
	if (!format || size <= 0)
		return AVIERR_BADPARAM;
	if (!owner->writable)
		return AVIERR_READONLY;
	/* Only its colors may change once there is data. */
	if (self->format && self->count) {
		if (self->info.fccType != streamtypeVIDEO || size != self->format_size ||
			((const BITMAPINFOHEADER *)format)->biCompression != ((const BITMAPINFOHEADER *)self->format)->biCompression)
			return AVIERR_UNSUPPORTED;
	}
	if (!(copy = grab(size)))
		return AVIERR_MEMORY;
	CopyMemory(copy, format, size);
	EnterCriticalSection(&owner->guard);
	drop(self->format);
	self->format = copy;
	self->format_size = size;
	if (self->info.fccType == streamtypeVIDEO && size >= (LONG)sizeof(BITMAPINFOHEADER)) {
		const BITMAPINFOHEADER *const picture = (const BITMAPINFOHEADER *)copy;
		if (IsRectEmpty(&self->info.rcFrame))
			SetRect(&self->info.rcFrame, 0, 0, picture->biWidth, positive(picture->biHeight));
	} else if (self->info.fccType == streamtypeAUDIO && size >= (LONG)sizeof(WAVEFORMATEX) - 2 && !self->info.dwSampleSize)
		self->info.dwSampleSize = ((const WAVEFORMATEX *)copy)->nBlockAlign;
	owner->changed = TRUE;
	LeaveCriticalSection(&owner->guard);
	return AVIERR_OK;
}

static HRESULT WINAPI stream_read(IAVIStream *face, LONG start, LONG samples, void *buffer, LONG room, LONG *bytes, LONG *count)
{
	stream *const self = STREAM_OF(face);
	const LONG each = self->info.dwSampleSize;
	LONG sample = start - (LONG)self->info.dwStart, wanted, done = 0;
	HRESULT status = AVIERR_OK;
	UINT index;
	if (bytes)
		*bytes = 0;
	if (count)
		*count = 0;
	if (sample < 0 || sample >= self->samples || !self->count)
		return sample == self->samples ? AVIERR_OK : AVIERR_BADPARAM;
	index = chunk_of(self, sample);
	if (!each) {
		const entry *const item = &self->entries[index];
		if (bytes)
			*bytes = item->size;
		if (count)
			*count = 1;
		if (!buffer)
			return AVIERR_OK;
		if (room < (LONG)item->size) {
			if (count)
				*count = 0;
			return AVIERR_BUFFERTOOSMALL;
		}
		EnterCriticalSection(&self->owner->guard);
		if (item->size && !read_at(self->owner, item->offset, buffer, item->size))
			status = AVIERR_FILEREAD;
		LeaveCriticalSection(&self->owner->guard);
		return status;
	}
	/* A convenient number is what is left of the chunk. */
	wanted = samples == AVISTREAMREAD_CONVENIENT ? self->entries[index].first + samples_of(self, index) - sample : samples;
	if (!wanted)
		wanted = room / each;
	wanted = at_most(wanted, self->samples - sample);
	if (buffer) {
		if (room < each)
			return AVIERR_BUFFERTOOSMALL;
		wanted = at_most(wanted, room / each);
		EnterCriticalSection(&self->owner->guard);
		while (done < wanted) {
			const LONG inside = sample + done - self->entries[index].first, part = at_most(wanted - done, samples_of(self, index) - inside);
			if (part && !read_at(self->owner, self->entries[index].offset + (ULONGLONG)inside * each, (BYTE *)buffer + done * each, part * each)) {
				status = AVIERR_FILEREAD;
				break;
			}
			done += part;
			++index;
		}
		LeaveCriticalSection(&self->owner->guard);
	} else
		done = wanted;
	if (bytes)
		*bytes = done * each;
	if (count)
		*count = done;
	return status;
}

static HRESULT append_chunk(stream *self, const void *bytes, LONG size, DWORD flags)
{
	file *const owner = self->owner;
	const DWORD head[2] = {chunk_id(self), (DWORD)size};
	/* The old index has four bytes for a place. */
	if (owner->end + size + CHUNK > 0xFF000000)
		return AVIERR_FILEWRITE;
	if (owner->wave) {
		if (!write_at(owner, owner->end, bytes, size))
			return AVIERR_FILEWRITE;
		if (self->count) {
			self->entries[0].size += size;
			self->samples += size / self->info.dwSampleSize;
			self->info.dwLength = self->samples;
		} else if (!add_entry(self, owner->end, size, AVIIF_KEYFRAME))
			return AVIERR_MEMORY;
		owner->end += size;
		return AVIERR_OK;
	}
	owner->end += owner->end & 1;
	if (!write_at(owner, owner->end, head, sizeof head) || (size && !write_at(owner, owner->end + CHUNK, bytes, size)) ||
		((size & 1) && !write_at(owner, owner->end + CHUNK + size, "", 1)))
		return AVIERR_FILEWRITE;
	if (!add_entry(self, owner->end + CHUNK, size, flags & (AVIIF_KEYFRAME | AVIIF_COMPUSE | AVIIF_NOTIME)))
		return AVIERR_MEMORY;
	owner->end += CHUNK + size + (size & 1);
	return AVIERR_OK;
}

static HRESULT WINAPI stream_write(IAVIStream *face, LONG start, LONG samples, void *bytes, LONG size, DWORD flags, LONG *written, LONG *written_bytes)
{
	stream *const self = STREAM_OF(face);
	file *const owner = self->owner;
	const LONG each = self->info.dwSampleSize;
	LONG sample = start < 0 ? self->samples : start - (LONG)self->info.dwStart;
	HRESULT status;
	if (written)
		*written = 0;
	if (written_bytes)
		*written_bytes = 0;
	if ((!bytes && size) || size < 0 || sample < 0 || (each && size % each))
		return AVIERR_BADPARAM;
	if (!owner->writable)
		return AVIERR_READONLY;
	if (!self->format)
		return AVIERR_ERROR;
	EnterCriticalSection(&owner->guard);
	owner->changed = TRUE;
	status = begin_data(owner);
	if (status == AVIERR_OK && sample < self->samples) {
		/* Over what is there, when it fits. */
		const UINT index = chunk_of(self, sample);
		const LONG inside = each ? (sample - self->entries[index].first) * each : 0;
		if (inside + size > (LONG)self->entries[index].size)
			status = AVIERR_UNSUPPORTED;
		else if (!write_at(owner, self->entries[index].offset + inside, bytes, size))
			status = AVIERR_FILEWRITE;
	} else if (status == AVIERR_OK) {
		/* Frames passed over show the one before them. */
		if (each && sample > self->samples)
			status = AVIERR_UNSUPPORTED;
		while (status == AVIERR_OK && self->samples < sample)
			status = append_chunk(self, NULL, 0, 0);
		if (status == AVIERR_OK)
			status = append_chunk(self, bytes, size, flags);
	}
	LeaveCriticalSection(&owner->guard);
	if (status != AVIERR_OK)
		return status;
	if (written)
		*written = each ? size / each : 1;
	if (written_bytes)
		*written_bytes = size;
	return AVIERR_OK;
}

static HRESULT WINAPI stream_delete(IAVIStream *face, LONG start, LONG samples)
{
	stream *const self = STREAM_OF(face);
	const LONG sample = start - (LONG)self->info.dwStart;
	if (sample < 0 || samples < 0 || sample + samples > self->samples)
		return AVIERR_BADPARAM;
	if (!self->owner->writable)
		return AVIERR_READONLY;
	if (self->info.dwSampleSize)
		return AVIERR_UNSUPPORTED;
	EnterCriticalSection(&self->owner->guard);
	MoveMemory(self->entries + sample, self->entries + sample + samples, (self->count - sample - samples) * sizeof *self->entries);
	self->count -= samples;
	self->samples -= samples;
	self->info.dwLength = self->samples;
	for (UINT index = sample; index < self->count; ++index)
		self->entries[index].first = index;
	self->owner->changed = TRUE;
	LeaveCriticalSection(&self->owner->guard);
	return AVIERR_OK;
}

static HRESULT WINAPI stream_read_data(IAVIStream *face, DWORD id, void *bytes, LONG *size)
{
	return size ? get_block(&STREAM_OF(face)->extra, id, bytes, size) : AVIERR_BADPARAM;
}

static HRESULT WINAPI stream_write_data(IAVIStream *face, DWORD id, void *bytes, LONG size)
{
	stream *const self = STREAM_OF(face);
	if (!self->owner->writable)
		return AVIERR_READONLY;
	self->owner->changed = TRUE;
	return put_block(&self->extra, id, bytes, size);
}

static HRESULT WINAPI stream_set_info(IAVIStream *face, AVISTREAMINFOW *info, LONG size) { return E_FAIL; }

static IAVIStreamVtbl stream_table = {stream_query, stream_reference, stream_release, stream_create, stream_info, stream_find, stream_read_format,
	stream_set_format, stream_read, stream_write, stream_delete, stream_read_data, stream_write_data, stream_set_info};

static stream *new_stream(file *self)
{
	stream *const made = self->count < STREAMS ? grab(sizeof *made) : NULL;
	if (!made)
		return NULL;
	made->face.lpVtbl = &stream_table;
	made->owner = self;
	made->info.dwScale = made->info.dwRate = 1;
	made->info.dwQuality = ICQUALITY_DEFAULT;
	return self->streams[self->count++] = made;
}

static void drop_stream(stream *self)
{
	drop(self->format);
	drop(self->entries);
	drop_blocks(&self->extra);
	drop(self);
}

/* ---- The file ---- */

static HRESULT WINAPI file_query(IAVIFile *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IAVIFile))
		*out = face;
	else if (IsEqualIID(iid, &IID_IPersist) || IsEqualIID(iid, &IID_IPersistFile))
		*out = &FILE_OF(face)->saved;
	else
		return E_NOINTERFACE;
	IAVIFile_AddRef(face);
	return S_OK;
}

static ULONG WINAPI file_reference(IAVIFile *face) { return InterlockedIncrement(&FILE_OF(face)->references); }

static ULONG WINAPI file_release(IAVIFile *face)
{
	file *const self = FILE_OF(face);
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	if (self->handle != INVALID_HANDLE_VALUE) {
		finish(self);
		CloseHandle(self->handle);
	}
	for (UINT index = 0; index < self->count; ++index)
		drop_stream(self->streams[index]);
	drop_blocks(&self->extra);
	DeleteCriticalSection(&self->guard);
	drop(self);
	return 0;
}

static void describe(file *self, AVIFILEINFOW *info)
{
	ZeroMemory(info, sizeof *info);
	info->dwFlags = self->wave ? AVIFILEINFO_ISINTERLEAVED | AVIFILEINFO_HASINDEX : self->flags | AVIFILEINFO_HASINDEX;
	info->dwCaps = AVIFILECAPS_CANREAD | AVIFILECAPS_CANWRITE | (self->wave ? AVIFILECAPS_ALLKEYFRAMES | AVIFILECAPS_NOCOMPRESSION : 0);
	info->dwStreams = self->count;
	info->dwScale = info->dwRate = 1;
	for (UINT index = 0; index < self->count; ++index) {
		const stream *const one = self->streams[index];
		const LONG time = MulDiv(one->samples, one->info.dwScale, one->info.dwRate);
		ULONGLONG bytes = 0;
		info->dwSuggestedBufferSize = max(info->dwSuggestedBufferSize, one->info.dwSuggestedBufferSize);
		for (UINT each = 0; each < one->count; ++each)
			bytes += one->entries[each].size;
		info->dwMaxBytesPerSec += (DWORD)(time ? bytes / time : bytes);
		if (one->info.fccType == streamtypeVIDEO) {
			info->dwWidth = max(info->dwWidth, (DWORD)(one->info.rcFrame.right - one->info.rcFrame.left));
			info->dwHeight = max(info->dwHeight, (DWORD)(one->info.rcFrame.bottom - one->info.rcFrame.top));
		}
		/* The file counts in the units of its first stream. */
		if (!index) {
			info->dwScale = one->info.dwScale;
			info->dwRate = one->info.dwRate;
		}
		info->dwLength = max(info->dwLength, (DWORD)((ULONGLONG)(one->samples + one->info.dwStart) * one->info.dwScale * info->dwRate /
			((ULONGLONG)one->info.dwRate * info->dwScale)));
	}
	lstrcpyW(info->szFileType, self->wave ? L"Waveform Audio" : L"Audio Video Interleave");
}

static HRESULT WINAPI file_info(IAVIFile *face, AVIFILEINFOW *info, LONG size)
{
	AVIFILEINFOW all;
	if (!info || size < 0)
		return AVIERR_BADPARAM;
	describe(FILE_OF(face), &all);
	CopyMemory(info, &all, at_most(size, sizeof all));
	return size < (LONG)sizeof all ? AVIERR_BUFFERTOOSMALL : AVIERR_OK;
}

/* The place of a stream among all of them, by its number among those of a type. */
static int number_of(const file *self, DWORD type, LONG number)
{
	if (number < 0)
		number = 0;
	for (UINT index = 0; index < self->count; ++index)
		if ((!type || self->streams[index]->info.fccType == type) && !number--)
			return index;
	return -1;
}

static HRESULT WINAPI file_stream(IAVIFile *face, IAVIStream **out, DWORD type, LONG number)
{
	file *const self = FILE_OF(face);
	const int index = number_of(self, type, number);
	if (!out)
		return AVIERR_BADPARAM;
	*out = NULL;
	if (index < 0)
		return AVIERR_NODATA;
	*out = &self->streams[index]->face;
	IAVIStream_AddRef(*out);
	return AVIERR_OK;
}

static HRESULT WINAPI file_create_stream(IAVIFile *face, IAVIStream **out, AVISTREAMINFOW *info)
{
	file *const self = FILE_OF(face);
	stream *made;
	if (!out || !info)
		return AVIERR_BADPARAM;
	*out = NULL;
	if (!self->writable)
		return AVIERR_READONLY;
	if (self->wave && (self->count || info->fccType != streamtypeAUDIO))
		return AVIERR_UNSUPPORTED;
	EnterCriticalSection(&self->guard);
	if ((made = new_stream(self))) {
		made->info = *info;
		made->info.dwLength = made->info.dwEditCount = made->info.dwFormatChangeCount = 0;
		made->info.dwCaps = AVIFILECAPS_CANREAD | AVIFILECAPS_CANWRITE;
		made->info.dwScale = info->dwScale ? info->dwScale : 1;
		made->info.dwRate = info->dwRate ? info->dwRate : 1;
		made->info.dwSuggestedBufferSize = 0;
		if (info->fccType == streamtypeVIDEO)
			made->info.dwSampleSize = 0;
		self->changed = TRUE;
		*out = &made->face;
		IAVIStream_AddRef(*out);
	}
	LeaveCriticalSection(&self->guard);
	return made ? AVIERR_OK : AVIERR_MEMORY;
}

static HRESULT WINAPI file_write_data(IAVIFile *face, DWORD id, void *bytes, LONG size)
{
	file *const self = FILE_OF(face);
	if (!self->writable)
		return AVIERR_READONLY;
	self->changed = TRUE;
	return put_block(&self->extra, id, bytes, size);
}

static HRESULT WINAPI file_read_data(IAVIFile *face, DWORD id, void *bytes, LONG *size)
{
	return size ? get_block(&FILE_OF(face)->extra, id, bytes, size) : AVIERR_BADPARAM;
}

/* Chunks lie in the order they are written in, with no records around them. */
static HRESULT WINAPI file_end_record(IAVIFile *face)
{
	FILE_OF(face)->flags |= AVIF_ISINTERLEAVED;
	return AVIERR_OK;
}

static HRESULT WINAPI file_delete_stream(IAVIFile *face, DWORD type, LONG number)
{
	file *const self = FILE_OF(face);
	const int index = number_of(self, type, number);
	if (index < 0)
		return AVIERR_NODATA;
	/* The chunks carry the numbers of their streams, so only the last one can go once there are any. */
	if (!self->writable || self->streams[index]->references || (self->data && (UINT)index + 1 != self->count))
		return AVIERR_UNSUPPORTED;
	drop_stream(self->streams[index]);
	MoveMemory(self->streams + index, self->streams + index + 1, (self->count - index - 1) * sizeof *self->streams);
	--self->count;
	self->changed = TRUE;
	return AVIERR_OK;
}

static IAVIFileVtbl file_table = {file_query, file_reference, file_release, file_info, file_stream, file_create_stream, file_write_data, file_read_data,
	file_end_record, file_delete_stream};

/* ---- The file by its name ---- */

static HRESULT open_named(file *self, const WCHAR *path, UINT mode, DWORD attributes)
{
	const BOOL create = (mode & OF_CREATE) != 0;
	const UINT access = mode & (OF_WRITE | OF_READWRITE), sharing = mode & 0x70;
	DWORD head[3];
	LARGE_INTEGER size;
	HRESULT status;
	self->writable = create || access;
	self->handle = CreateFileW(path, GENERIC_READ | (self->writable ? GENERIC_WRITE : 0),
		sharing == OF_SHARE_EXCLUSIVE ? 0 : sharing == OF_SHARE_DENY_WRITE ? FILE_SHARE_READ : sharing == OF_SHARE_DENY_READ ? FILE_SHARE_WRITE :
		FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, create ? CREATE_ALWAYS : OPEN_EXISTING, attributes, NULL);
	if (self->handle == INVALID_HANDLE_VALUE)
		return AVIERR_FILEOPEN;
	lstrcpynW(self->path, path, MAX_PATH);
	if (create) {
		self->changed = TRUE;
		return AVIERR_OK;
	}
	if (!GetFileSizeEx(self->handle, &size) || !read_at(self, 0, head, sizeof head))
		return AVIERR_FILEREAD;
	if (head[0] != FOURCC_RIFF)
		return AVIERR_BADFORMAT;
	self->wave = head[2] == FCC('W', 'A', 'V', 'E');
	if (!self->wave && head[2] != formtypeAVI)
		return AVIERR_BADFORMAT;
	status = self->wave ? read_wave(self, size.QuadPart) : read_avi(self, size.QuadPart);
	/* Files with places past four bytes are only read. */
	if (size.QuadPart > 0xFF000000)
		self->writable = FALSE;
	return status;
}

#define FROM_SAVED(face) CONTAINING_RECORD(face, file, saved)
static HRESULT WINAPI saved_query(IPersistFile *face, REFIID iid, void **out) { return file_query(&FROM_SAVED(face)->face, iid, out); }
static ULONG WINAPI saved_reference(IPersistFile *face) { return file_reference(&FROM_SAVED(face)->face); }
static ULONG WINAPI saved_release(IPersistFile *face) { return file_release(&FROM_SAVED(face)->face); }
static HRESULT WINAPI saved_class(IPersistFile *face, CLSID *out)
{
	if (!out)
		return E_POINTER;
	*out = CLSID_AVIFile;
	if (FROM_SAVED(face)->wave)
		out->Data1 = 0x00020003;
	return S_OK;
}
static HRESULT WINAPI saved_dirty(IPersistFile *face) { return FROM_SAVED(face)->changed ? S_OK : S_FALSE; }
static HRESULT WINAPI saved_load(IPersistFile *face, const WCHAR *path, DWORD mode)
{
	file *const self = FROM_SAVED(face);
	return !path ? AVIERR_BADPARAM : self->handle != INVALID_HANDLE_VALUE ? AVIERR_ERROR : open_named(self, path, mode, FILE_ATTRIBUTE_NORMAL);
}
static HRESULT WINAPI saved_save(IPersistFile *face, const WCHAR *path, BOOL remember) { return finish(FROM_SAVED(face)); }
static HRESULT WINAPI saved_done(IPersistFile *face, const WCHAR *path) { return S_OK; }
static HRESULT WINAPI saved_name(IPersistFile *face, WCHAR **out)
{
	file *const self = FROM_SAVED(face);
	if (!out)
		return E_POINTER;
	if (!(*out = CoTaskMemAlloc((lstrlenW(self->path) + 1) * sizeof(WCHAR))))
		return E_OUTOFMEMORY;
	lstrcpyW(*out, self->path);
	return S_OK;
}
static IPersistFileVtbl saved_table = {saved_query, saved_reference, saved_release, saved_class, saved_dirty, saved_load, saved_save, saved_done, saved_name};

static file *new_file(void)
{
	file *const self = grab(sizeof *self);
	if (!self)
		return NULL;
	self->face.lpVtbl = &file_table;
	self->saved.lpVtbl = &saved_table;
	self->references = 1;
	self->handle = INVALID_HANDLE_VALUE;
	InitializeCriticalSection(&self->guard);
	return self;
}

static HRESULT made_file(const WCHAR *path, UINT mode, DWORD attributes, BOOL wave, IAVIFile **out)
{
	file *const self = new_file();
	HRESULT status;
	*out = NULL;
	if (!self)
		return AVIERR_MEMORY;
	self->wave = wave;
	status = open_named(self, path, mode, attributes);
	if (status == AVIERR_OK)
		*out = &self->face;
	else
		IAVIFile_Release(&self->face);
	return status;
}

HRESULT open_file(const WCHAR *path, UINT mode, BOOL wave, IAVIFile **out) { return made_file(path, mode, FILE_ATTRIBUTE_NORMAL, wave, out); }

#define PASSING (FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE)

static BOOL passing_path(WCHAR *path)
{
	WCHAR folder[MAX_PATH];
	return GetTempPathW(MAX_PATH - 16, folder) && GetTempFileNameW(folder, L"avi", 0, path);
}

HRESULT temporary_file(IAVIFile **out)
{
	WCHAR path[MAX_PATH];
	*out = NULL;
	return passing_path(path) ? made_file(path, OF_CREATE | OF_READWRITE, PASSING, FALSE, out) : AVIERR_FILEOPEN;
}

HRESULT file_of_bytes(const void *bytes, DWORD size, IAVIFile **out)
{
	WCHAR path[MAX_PATH];
	HANDLE handle;
	DWORD done = 0;
	HRESULT status;
	*out = NULL;
	if (!passing_path(path))
		return AVIERR_FILEOPEN;
	handle = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
	if (handle != INVALID_HANDLE_VALUE) {
		WriteFile(handle, bytes, size, &done, NULL);
		CloseHandle(handle);
	}
	status = done == size ? made_file(path, OF_READ, PASSING, FALSE, out) : AVIERR_FILEWRITE;
	if (FAILED(status))
		DeleteFileW(path);
	return status;
}

HRESULT empty_file(REFIID iid, void **out)
{
	file *const self = new_file();
	HRESULT status;
	if (!self)
		return E_OUTOFMEMORY;
	status = file_query(&self->face, iid, out);
	IAVIFile_Release(&self->face);
	return status;
}

HGLOBAL bytes_of_file(IAVIFile *face)
{
	file *const self = FILE_OF(face);
	LARGE_INTEGER size;
	HGLOBAL memory;
	if (face->lpVtbl != &file_table || self->handle == INVALID_HANDLE_VALUE || FAILED(finish(self)) || !GetFileSizeEx(self->handle, &size) || size.HighPart)
		return NULL;
	if (!(memory = GlobalAlloc(GMEM_MOVEABLE, size.LowPart)))
		return NULL;
	if (!read_at(self, 0, GlobalLock(memory), size.LowPart)) {
		GlobalUnlock(memory);
		GlobalFree(memory);
		return NULL;
	}
	GlobalUnlock(memory);
	return memory;
}
