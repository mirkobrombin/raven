/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The parts of shlwapi.dll programs reach by number: lists of data blocks in memory and in streams, arrays that grow, and beside them the
 * searches of text and the streams over files, with what is out of the ordinary in each. */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <shlwapi.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "shlwapi_lists_answers.inc"
#endif

static HMODULE library;

static void *numbered(int ordinal)
{
	return (void *)GetProcAddress(library, MAKEINTRESOURCEA(ordinal));
}

/* ---- a stream that writes down what is asked of it ---- */

typedef struct {
	IStream iface;
	BYTE data[1024];
	ULONG size, at, limit;
	HRESULT failure;
} told_stream;

static HRESULT WINAPI told_query(IStream *iface, REFIID iid, void **out)
{
	*out = iface;
	return S_OK;
}

static ULONG WINAPI told_count(IStream *iface)
{
	return 1;
}

static HRESULT WINAPI told_read(IStream *iface, void *buffer, ULONG size, ULONG *done)
{
	told_stream *self = (told_stream *)iface;
	const ULONG count = min(min(size, self->limit), self->size - self->at);
	note(" r%lu", size);
	if (FAILED(self->failure))
		return self->failure;
	CopyMemory(buffer, self->data + self->at, count);
	self->at += count;
	if (done)
		*done = count;
	return count == size ? S_OK : S_FALSE;
}

static HRESULT WINAPI told_write(IStream *iface, const void *buffer, ULONG size, ULONG *done)
{
	told_stream *self = (told_stream *)iface;
	const ULONG count = min(min(size, self->limit), sizeof self->data - self->at);
	note(" w%lu", size);
	if (FAILED(self->failure))
		return self->failure;
	CopyMemory(self->data + self->at, buffer, count);
	self->at += count;
	self->size = max(self->size, self->at);
	if (done)
		*done = count;
	return S_OK;
}

static HRESULT WINAPI told_seek(IStream *iface, LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *position)
{
	told_stream *self = (told_stream *)iface;
	note(" s%ld:%ld:%d", move.LowPart, origin, position != NULL);
	const LONGLONG target = move.QuadPart + (origin == STREAM_SEEK_CUR ? self->at : origin == STREAM_SEEK_END ? self->size : 0);
	self->at = (ULONG)max(0, min(target, (LONGLONG)self->size));
	if (position)
		position->QuadPart = self->at;
	return S_OK;
}

static HRESULT WINAPI told_stat(IStream *iface, STATSTG *stat, DWORD flags)
{
	note(" i%lu", flags);
	ZeroMemory(stat, sizeof *stat);
	stat->cbSize.QuadPart = ((told_stream *)iface)->size;
	return S_OK;
}

static HRESULT WINAPI told_nothing(IStream *iface)
{
	note(" other");
	return E_NOTIMPL;
}

static IStreamVtbl told_table;

static void told_start(told_stream *self)
{
	told_table.QueryInterface = told_query;
	told_table.AddRef = told_table.Release = told_count;
	told_table.Read = told_read;
	told_table.Write = told_write;
	told_table.Seek = told_seek;
	told_table.Stat = told_stat;
	told_table.Revert = told_nothing;
	ZeroMemory(self, sizeof *self);
	self->iface.lpVtbl = &told_table;
	self->limit = ~0u;
}

/* ---- lists of data blocks ---- */

static BOOL (WINAPI *add_block)(DATABLOCK_HEADER **list, const DATABLOCK_HEADER *block);
static BOOL (WINAPI *remove_block)(DATABLOCK_HEADER **list, DWORD signature);
static DATABLOCK_HEADER *(WINAPI *find_block)(DATABLOCK_HEADER *list, DWORD signature);
static HRESULT (WINAPI *write_blocks)(IStream *stream, DATABLOCK_HEADER *list);
static HRESULT (WINAPI *read_blocks)(IStream *stream, DATABLOCK_HEADER **list);
static void (WINAPI *free_blocks)(DATABLOCK_HEADER *list);

static void show_blocks(const char *what, const DATABLOCK_HEADER *list)
{
	const BYTE *at = (const BYTE *)list;
	note("%s:", what);
	if (!list) {
		note(" none\n");
		return;
	}
	note(" %d bytes", (int)LocalSize((HLOCAL)list));
	while (((const DATABLOCK_HEADER *)at)->cbSize) {
		const DATABLOCK_HEADER *block = (const DATABLOCK_HEADER *)at;
		note(" [%lu %lx", block->cbSize, block->dwSignature);
		for (DWORD index = sizeof *block; index < block->cbSize; index += 4)
			note(" %lx", *(const DWORD *)(at + index));
		note("]");
		at += block->cbSize;
	}
	note("\n");
}

static BOOL add_one(DATABLOCK_HEADER **list, DWORD size, DWORD signature)
{
	BYTE bytes[128];
	for (int index = 0; index < 128; ++index)
		bytes[index] = (BYTE)(index * 3 + signature);
	((DATABLOCK_HEADER *)bytes)->cbSize = size;
	((DATABLOCK_HEADER *)bytes)->dwSignature = signature;
	return add_block(list, (DATABLOCK_HEADER *)bytes);
}
