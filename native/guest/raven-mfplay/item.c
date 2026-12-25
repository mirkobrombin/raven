/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Media items: a source with its streams, and what of it is to be played. */
#define INITGUID
#include "mfplay.h"

static const GUID no_kind;

#define ITEM(face) ((item *)(face))

void *grab(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
void drop(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

static HRESULT WINAPI item_query(IMFPMediaItem *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IMFPMediaItem) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFPMediaItem_AddRef(face);
	return S_OK;
}

static ULONG WINAPI item_reference(IMFPMediaItem *face) { return InterlockedIncrement(&ITEM(face)->references); }

static ULONG WINAPI item_release(IMFPMediaItem *face)
{
	item *const self = ITEM(face);
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	for (DWORD index = 0; self->sinks && index < self->count; ++index)
		if (self->sinks[index])
			IUnknown_Release(self->sinks[index]);
	drop(self->sinks);
	if (self->streams)
		IMFPresentationDescriptor_Release(self->streams);
	if (self->source) {
		/* A source the program made is the program's to shut down. */
		if (self->url)
			IMFMediaSource_Shutdown(self->source);
		IMFMediaSource_Release(self->source);
	}
	if (self->object)
		IUnknown_Release(self->object);
	drop(self->url);
	leave_player(self->owner);
	drop(self);
	return 0;
}

static HRESULT WINAPI item_player(IMFPMediaItem *face, IMFPMediaPlayer **out) { return program_player(ITEM(face)->owner, out); }

static HRESULT WINAPI item_url(IMFPMediaItem *face, LPWSTR *out)
{
	const item *const self = ITEM(face);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!self->url)
		return MF_E_NOT_FOUND;
	if (!(*out = CoTaskMemAlloc((lstrlenW(self->url) + 1) * sizeof **out)))
		return E_OUTOFMEMORY;
	lstrcpyW(*out, self->url);
	return S_OK;
}

static HRESULT WINAPI item_object(IMFPMediaItem *face, IUnknown **out)
{
	const item *const self = ITEM(face);
	if (!out)
		return E_POINTER;
	if ((*out = self->object))
		IUnknown_AddRef(*out);
	return *out ? S_OK : MF_E_NOT_FOUND;
}

static HRESULT WINAPI item_user(IMFPMediaItem *face, DWORD_PTR *out)
{
	if (!out)
		return E_POINTER;
	*out = ITEM(face)->user;
	return S_OK;
}

static HRESULT WINAPI item_set_user(IMFPMediaItem *face, DWORD_PTR user)
{
	ITEM(face)->user = user;
	return S_OK;
}
