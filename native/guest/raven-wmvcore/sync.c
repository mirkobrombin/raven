/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The reader that hands over one sample at a time, when the program asks for it. */
#include "wmvcore.h"

typedef struct {
	IWMSyncReader2 face;
	LONG references;
	CRITICAL_SECTION lock;
	film film;
} reader;

static HRESULT entered(reader *self)
{
	EnterCriticalSection(&self->lock);
	if (self->film.opened)
		return S_OK;
	LeaveCriticalSection(&self->lock);
	return NS_E_INVALID_REQUEST;
}
static HRESULT left(reader *self, HRESULT status)
{
	LeaveCriticalSection(&self->lock);
	return status;
}
/* Answers with what `action` says of the open file. */
#define WITH_FILM(action) \
	reader *const self = (reader *)face; \
	const HRESULT status = entered(self); \
	return FAILED(status) ? status : left(self, action)

static HRESULT WINAPI sync_query(IWMSyncReader2 *face, REFIID iid, void **out)
{
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IWMSyncReader) || same(iid, &IID_IWMSyncReader2) ? (void *)face : film_face(&((reader *)face)->film, iid);
	if (!*out)
		return E_NOINTERFACE;
	IWMSyncReader2_AddRef(face);
	return S_OK;
}
static ULONG WINAPI sync_reference(IWMSyncReader2 *face) { return (ULONG)InterlockedIncrement(&((reader *)face)->references); }
static ULONG WINAPI sync_release(IWMSyncReader2 *face)
{
	reader *const self = (reader *)face;
	const LONG count = InterlockedDecrement(&self->references);
	if (!count) {
		close_film(&self->film);
		DeleteCriticalSection(&self->lock);
		LocalFree(self);
	}
	return (ULONG)count;
}

static HRESULT open(reader *self, const WCHAR *name, IStream *from)
{
	EnterCriticalSection(&self->lock);
	return left(self, open_film(&self->film, name, from));
}
static HRESULT WINAPI sync_open(IWMSyncReader2 *face, const WCHAR *name) { return name ? open((reader *)face, name, NULL) : E_INVALIDARG; }
static HRESULT WINAPI sync_open_stream(IWMSyncReader2 *face, IStream *from) { return from ? open((reader *)face, NULL, from) : E_INVALIDARG; }
static HRESULT closed(film *self)
{
	close_film(self);
	return S_OK;
}
static HRESULT WINAPI sync_close(IWMSyncReader2 *face) { WITH_FILM(closed(&self->film)); }

static HRESULT range(film *self, QWORD from, LONGLONG duration)
{
	film_range(self, from, duration);
	return S_OK;
}
static HRESULT WINAPI sync_range(IWMSyncReader2 *face, QWORD from, LONGLONG duration) { WITH_FILM(range(&self->film, from, duration)); }
