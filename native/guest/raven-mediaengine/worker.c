/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The thread of an engine: it opens the film, moves the player and tells the program, one thing after the other. */
#include "engine.h"

enum { TICK = 250 };

static const GUID by_time;

BOOL ask(engine *self, deed what, DWORD number, DWORD_PTR first, DWORD second)
{
	job *const added = grab(sizeof *added);
	if (!added)
		return FALSE;
	*added = (job){NULL, what, number, first, second};
	EnterCriticalSection(&self->guard);
	if (self->last)
		self->last->next = added;
	else
		self->jobs = added;
	self->last = added;
	LeaveCriticalSection(&self->guard);
	SetEvent(self->bell);
	return TRUE;
}

static BOOL take(engine *self, job *out)
{
	job *first;
	EnterCriticalSection(&self->guard);
	if ((first = self->jobs) && !(self->jobs = first->next))
		self->last = NULL;
	LeaveCriticalSection(&self->guard);
	if (!first)
		return FALSE;
	*out = *first;
	drop(first);
	return TRUE;
}

static void tell(engine *self, DWORD event, DWORD_PTR first, DWORD second)
{
	if (!self->shut)
		IMFMediaEngineNotify_EventNotify(self->callback, event, first, second);
}

static LONGLONG units(double seconds) { return (LONGLONG)(seconds * 10000000.0 + 0.5); }

/* ---- Opening ---- */

typedef struct {
	IMFAsyncCallback face;
	LONG references;
	HANDLE done;
	IMFAsyncResult *result;
} opened;

static HRESULT WINAPI opened_query(IMFAsyncCallback *face, REFIID iid, void **out)
{
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IMFAsyncCallback) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFAsyncCallback_AddRef(face);
	return S_OK;
}
static ULONG WINAPI opened_reference(IMFAsyncCallback *face) { return InterlockedIncrement(&((opened *)face)->references); }
static ULONG WINAPI opened_release(IMFAsyncCallback *face)
{
	opened *const self = (opened *)face;
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	if (self->result)
		IMFAsyncResult_Release(self->result);
	CloseHandle(self->done);
	drop(self);
	return 0;
}
static HRESULT WINAPI opened_parameters(IMFAsyncCallback *face, DWORD *flags, DWORD *queue) { return E_NOTIMPL; }
static HRESULT WINAPI opened_invoke(IMFAsyncCallback *face, IMFAsyncResult *result)
{
	opened *const self = (opened *)face;
	IMFAsyncResult_AddRef(self->result = result);
	SetEvent(self->done);
	return S_OK;
}
static IMFAsyncCallbackVtbl opened_table = {opened_query, opened_reference, opened_release, opened_parameters, opened_invoke};

/* What the program's own opener makes of an address, or NULL. */
static IUnknown *from_extension(engine *self, BSTR url)
{
	IUnknown *made = NULL, *cookie = NULL;
	opened *wait;
	if (!self->extension || !(wait = grab(sizeof *wait)))
		return NULL;
	wait->face.lpVtbl = &opened_table;
	wait->references = 1;
	wait->done = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (SUCCEEDED(IMFMediaEngineExtension_BeginCreateObject(self->extension, url, NULL, MF_OBJECT_MEDIASOURCE, &cookie, &wait->face, NULL))) {
		const HANDLE either[2] = {wait->done, self->closing};
		if (WaitForMultipleObjects(2, either, FALSE, INFINITE) == WAIT_OBJECT_0)
			IMFMediaEngineExtension_EndCreateObject(self->extension, wait->result, &made);
		else if (cookie)
			IMFMediaEngineExtension_CancelObjectCreation(self->extension, cookie);
		if (cookie)
			IUnknown_Release(cookie);
	}
	IMFAsyncCallback_Release(&wait->face);
	return made;
}

static HRESULT open_url(engine *self, BSTR url, IMFPMediaItem **out)
{
	IUnknown *const made = from_extension(self, url);
	HRESULT status;
	if (!made)
		return IMFPMediaPlayer_CreateMediaItemFromURL(self->player, url, TRUE, 0, out);
	status = IMFPMediaPlayer_CreateMediaItemFromObject(self->player, made, TRUE, 0, out);
	IUnknown_Release(made);
	return status;
}

/* The first of the program's choices that can be opened. */
static HRESULT open_film(engine *self, IMFPMediaItem **out)
{
	IMFMediaEngineSrcElements *choices;
	IMFByteStream *stream;
	BSTR url = NULL;
	HRESULT status = MF_E_UNSUPPORTED_BYTESTREAM_TYPE;
	EnterCriticalSection(&self->guard);
	if ((choices = self->choices))
		IMFMediaEngineSrcElements_AddRef(choices);
	if ((stream = self->stream))
		IMFByteStream_AddRef(stream);
	if (self->url)
		url = SysAllocString(self->url);
	LeaveCriticalSection(&self->guard);
	if (stream) {
		status = IMFPMediaPlayer_CreateMediaItemFromObject(self->player, (IUnknown *)stream, TRUE, 0, out);
		IMFByteStream_Release(stream);
	} else if (url)
		status = open_url(self, url, out);
	else if (choices)
		for (DWORD index = 0, count = IMFMediaEngineSrcElements_GetLength(choices); index < count && FAILED(status); ++index) {
			BSTR each = NULL;
			if (SUCCEEDED(IMFMediaEngineSrcElements_GetURL(choices, index, &each)) && each && SUCCEEDED(status = open_url(self, each, out))) {
				EnterCriticalSection(&self->guard);
				self->url = each;
				LeaveCriticalSection(&self->guard);
				each = NULL;
			}
			SysFreeString(each);
		}
	if (choices)
		IMFMediaEngineSrcElements_Release(choices);
	SysFreeString(url);
	return status;
}

/* A sink that hands over each picture when it is due, as rows of blue, green and red. */
static HRESULT make_taker(engine *self, IMFActivate **out)
{
	IMFMediaType *type;
	HRESULT status = MFCreateMediaType(&type);
	if (FAILED(status))
		return status;
	IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
	IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, self->picture.alpha ? &MFVideoFormat_ARGB32 : &MFVideoFormat_RGB32);
	status = MFCreateSampleGrabberSinkActivate(type, &self->taker, out);
	IMFMediaType_Release(type);
	return status;
}
