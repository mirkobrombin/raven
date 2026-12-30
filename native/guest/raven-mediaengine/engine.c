/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The engine as a program holds it: every method answers at once, and what takes time is left to the engine's thread. */
#define INITGUID
#include "engine.h"

#define ENGINE(face) ((engine *)(face))

void *grab(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
void drop(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

/* ---- Its life ---- */

void hold_engine(engine *self) { InterlockedIncrement(&self->uses); }

void leave_engine(engine *self)
{
	if (InterlockedDecrement(&self->uses))
		return;
	if (self->player)
		IMFPMediaPlayer_Release(self->player);
	if (self->choices)
		IMFMediaEngineSrcElements_Release(self->choices);
	if (self->stream)
		IMFByteStream_Release(self->stream);
	if (self->extension)
		IMFMediaEngineExtension_Release(self->extension);
	if (self->callback)
		IMFMediaEngineNotify_Release(self->callback);
	SysFreeString(self->url);
	CloseHandle(self->bell);
	CloseHandle(self->closing);
	free_canvas(&self->picture);
	DeleteCriticalSection(&self->guard);
	drop(self);
}

static HRESULT WINAPI engine_query(IMFMediaEngineEx *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IMFMediaEngine) || IsEqualIID(iid, &IID_IMFMediaEngineEx) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFMediaEngineEx_AddRef(face);
	return S_OK;
}

static ULONG WINAPI engine_reference(IMFMediaEngineEx *face) { return InterlockedIncrement(&ENGINE(face)->references); }

static HRESULT WINAPI engine_shutdown(IMFMediaEngineEx *face)
{
	engine *const self = ENGINE(face);
	EnterCriticalSection(&self->guard);
	const BOOL before = self->shut;
	self->shut = TRUE;
	LeaveCriticalSection(&self->guard);
	SetEvent(self->closing);
	return before ? MF_E_SHUTDOWN : S_OK;
}

static ULONG WINAPI engine_release(IMFMediaEngineEx *face)
{
	const LONG left = InterlockedDecrement(&ENGINE(face)->references);
	if (!left) {
		engine_shutdown(face);
		leave_engine(ENGINE(face));
	}
	return left;
}

/* ---- What most methods do ---- */

static HRESULT enter(engine *self)
{
	EnterCriticalSection(&self->guard);
	if (!self->shut)
		return S_OK;
	LeaveCriticalSection(&self->guard);
	return MF_E_SHUTDOWN;
}

static HRESULT leave(engine *self, HRESULT status)
{
	LeaveCriticalSection(&self->guard);
	return status;
}

static HRESULT asked(BOOL done) { return done ? S_OK : E_OUTOFMEMORY; }

/* The film with a reference for the caller, or NULL. */
static IMFPMediaItem *film_of(engine *self)
{
	IMFPMediaItem *film;
	EnterCriticalSection(&self->guard);
	if ((film = self->shut ? NULL : self->item))
		IMFPMediaItem_AddRef(film);
	LeaveCriticalSection(&self->guard);
	return film;
}

/* ---- What is played ---- */

/* Takes over the address and holds the others. */
static HRESULT set_film(engine *self, BSTR url, IMFByteStream *stream, IMFMediaEngineSrcElements *choices)
{
	const HRESULT status = enter(self);
	if (FAILED(status)) {
		SysFreeString(url);
		return status;
	}
	SysFreeString(self->url);
	if (stream)
		IMFByteStream_AddRef(stream);
	if (choices)
		IMFMediaEngineSrcElements_AddRef(choices);
	if (self->stream)
		IMFByteStream_Release(self->stream);
	if (self->choices)
		IMFMediaEngineSrcElements_Release(self->choices);
	self->url = url;
	self->stream = stream;
	self->choices = choices;
	leave(self, S_OK);
	return asked(ask(self, DO_LOAD, 0, 0, 0));
}

static BSTR copy_text(BSTR text) { return text && *text ? SysAllocString(text) : NULL; }

static HRESULT WINAPI engine_elements(IMFMediaEngineEx *face, IMFMediaEngineSrcElements *choices) { return set_film(ENGINE(face), NULL, NULL, choices); }
static HRESULT WINAPI engine_set_source(IMFMediaEngineEx *face, BSTR url) { return set_film(ENGINE(face), copy_text(url), NULL, NULL); }

static HRESULT WINAPI engine_set_stream(IMFMediaEngineEx *face, IMFByteStream *stream, BSTR url)
{
	return stream ? set_film(ENGINE(face), copy_text(url), stream, NULL) : E_POINTER;
}

static HRESULT WINAPI engine_source(IMFMediaEngineEx *face, BSTR *out)
{
	engine *const self = ENGINE(face);
	const HRESULT status = !out ? E_POINTER : enter(self);
	if (FAILED(status))
		return status;
	*out = SysAllocString(self->url ? self->url : L"");
	return leave(self, *out ? S_OK : E_OUTOFMEMORY);
}

static HRESULT WINAPI engine_load(IMFMediaEngineEx *face)
{
	return ENGINE(face)->shut ? MF_E_SHUTDOWN : asked(ask(ENGINE(face), DO_LOAD, 0, 0, 0));
}

static BOOL begins(const WCHAR *text, const WCHAR *with)
{
	const int length = lstrlenW(with);
	return CompareStringOrdinal(text, min(lstrlenW(text), length), with, length, TRUE) == CSTR_EQUAL;
}
