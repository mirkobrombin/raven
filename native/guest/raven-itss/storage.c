/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven itss component: the directories of a compiled help file as storages and its files as streams. Nothing in them can be changed. */
#include "chm.h"

typedef struct {
	IStorage face;
	LONG references;
	chm *file;
	/* With slashes at both ends. */
	WCHAR directory[1];
} storage;

typedef struct {
	IStream face;
	LONG references;
	chm *file;
	const entry *from;
	ULONGLONG at;
} stream;

typedef struct {
	IEnumSTATSTG face;
	LONG references;
	chm *file;
	int next;
	WCHAR directory[1];
} list;

static HRESULT refused(void) { return STG_E_ACCESSDENIED; }

static WCHAR *copy_name(const WCHAR *from, int length)
{
	WCHAR *const made = CoTaskMemAlloc((length + 1) * sizeof *made);
	if (made) {
		CopyMemory(made, from, length * sizeof *made);
		made[length] = 0;
	}
	return made;
}

/* The last part of a name, without the slash at the end of a directory. */
static void leaf_of(const WCHAR *name, const WCHAR **leaf, int *length)
{
	int end = lstrlenW(name), start;
	if (end > 1 && name[end - 1] == '/')
		--end;
	for (start = end; start && name[start - 1] != '/'; --start)
		;
	*leaf = name + start;
	*length = end - start;
}

/* ---- streams ---- */

static HRESULT WINAPI stream_QueryInterface(IStream *face, REFIID riid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!IsEqualGUID(riid, &IID_IUnknown) && !IsEqualGUID(riid, &IID_ISequentialStream) && !IsEqualGUID(riid, &IID_IStream))
		return E_NOINTERFACE;
	*out = face;
	IStream_AddRef(face);
	return S_OK;
}

static ULONG WINAPI stream_AddRef(IStream *face) { return InterlockedIncrement(&CONTAINING_RECORD(face, stream, face)->references); }

static ULONG WINAPI stream_Release(IStream *face)
{
	stream *const self = CONTAINING_RECORD(face, stream, face);
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		chm_drop(self->file);
		release_memory(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

static HRESULT WINAPI stream_Read(IStream *face, void *out, ULONG size, ULONG *got)
{
	stream *const self = CONTAINING_RECORD(face, stream, face);
	ULONG done = 0;
	const HRESULT status = out ? chm_read(self->file, self->from, self->at, out, size, &done) : STG_E_INVALIDPOINTER;
	self->at += done;
	if (got)
		*got = done;
	return FAILED(status) ? status : done == size ? S_OK : S_FALSE;
}

static HRESULT WINAPI stream_Write(IStream *face, const void *from, ULONG size, ULONG *done) { return refused(); }
