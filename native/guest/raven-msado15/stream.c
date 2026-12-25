/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: the Stream, bytes or a text in one of the character sets, kept in memory. */
#include "ado.h"
#include <mlang.h>

static const CLSID language_class = {0x275c23e2, 0x3747, 0x11d0, {0x9f, 0xea, 0x00, 0xaa, 0x00, 0x3f, 0x86, 0x46}};
static const IID language_iid = {0x275c23e1, 0x3747, 0x11d0, {0x9f, 0xea, 0x00, 0xaa, 0x00, 0x3f, 0x86, 0x46}};

enum { PAGE_WIDE = 1200, PAGE_WIDE_SWAPPED = 1201 };

typedef struct {
	object base;
	IStream bytes;
	ADOStreamConstruction construction;
	BYTE *data;
	ULONG size, room, position;
	StreamTypeEnum type;
	ConnectModeEnum mode;
	LineSeparatorEnum separator;
	WCHAR *charset;
	UINT page;
	BOOL open;
} stream;

HRESULT open_file(const WCHAR *path, BOOL write, BOOL replace, IStream **out)
{
	*out = NULL;
	if (write && !replace && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES)
		return fail(HRESULT_FROM_WIN32(ERROR_FILE_EXISTS));
	return SUCCEEDED(SHCreateStreamOnFileW(path, write ? STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE : STGM_READ | STGM_SHARE_DENY_WRITE, out)) ? S_OK :
		fail(write ? adErrWriteFile : adErrOpeningFile);
}

/* the bytes */

static HRESULT make_room(stream *self, ULONG size)
{
	BYTE *grown;
	ULONG room;
	if (size <= self->room)
		return S_OK;
	if (size > 0x7fffffff)
		return E_OUTOFMEMORY;
	room = max(size, min(self->room * 2, 0x7fffffff));
	if (!(grown = allocate(room)))
		return E_OUTOFMEMORY;
	CopyMemory(grown, self->data, self->size);
	release_memory(self->data);
	self->data = grown;
	self->room = room;
	return S_OK;
}

static HRESULT put_bytes(stream *self, const void *from, ULONG count)
{
	if (count > 0x7fffffff - self->position)
		return E_OUTOFMEMORY;
	if (FAILED(make_room(self, self->position + count)))
		return E_OUTOFMEMORY;
	CopyMemory(self->data + self->position, from, count);
	self->position += count;
	self->size = max(self->size, self->position);
	return S_OK;
}

static HRESULT need_open(const stream *self) { return self->open ? S_OK : fail(adErrObjectClosed); }

static HRESULT need_type(const stream *self, StreamTypeEnum type)
{
	const HRESULT status = need_open(self);
	return FAILED(status) ? status : self->type == type ? S_OK : fail(adErrIllegalOperation);
}

/* the text */

static ULONG mark_of(const stream *self, BYTE *out)
{
	static const BYTE utf8[] = {0xef, 0xbb, 0xbf}, wide[] = {0xff, 0xfe}, swapped[] = {0xfe, 0xff};
	const BYTE *const from = self->page == CP_UTF8 ? utf8 : self->page == PAGE_WIDE ? wide : self->page == PAGE_WIDE_SWAPPED ? swapped : NULL;
	const ULONG count = self->page == CP_UTF8 ? 3 : from ? 2 : 0;
	CopyMemory(out, from, count);
	return count;
}

static void skip_mark(stream *self)
{
	BYTE mark[3];
	const ULONG count = mark_of(self, mark);
	if (!self->position && count && self->size >= count && !memcmp(self->data, mark, count))
		self->position = count;
}
