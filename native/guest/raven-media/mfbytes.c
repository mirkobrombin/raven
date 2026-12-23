/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: byte streams over files and over the streams of COM. */
#include "mfplat.h"
#include <shlwapi.h>

typedef struct {
	IMFByteStream face;
	IMFAttributes attributes_face;
	IMFAttributes *attributes;
	LONG references;
	/* The position belongs to the stream below, so each access to it is one step under the lock. */
	CRITICAL_SECTION lock;
	IStream *stream;
	DWORD capabilities;
	/* A temporary file goes with the stream. */
	WCHAR *temporary;
} byte_stream;

/* A read or a write another thread does. It is the object of the result the program gets. */
typedef struct {
	IUnknown face;
	IMFAsyncCallback callback;
	LONG references;
	byte_stream *stream;
	IMFAsyncResult *result;
	BYTE *bytes;
	ULONG size, done;
	BOOL write;
} transfer;

static byte_stream *stream_of_attributes(IMFAttributes *self) { return CONTAINING_RECORD(self, byte_stream, attributes_face); }

/* ---- transfers ---- */

static HRESULT WINAPI transfer_query(IUnknown *self, REFIID iid, void **out)
{
	*out = guid_equal(iid, &IID_IUnknown) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IUnknown_AddRef(self);
	return S_OK;
}

static ULONG WINAPI transfer_reference(IUnknown *self) { return (ULONG)InterlockedIncrement(&((transfer *)self)->references); }

static ULONG WINAPI transfer_release(IUnknown *self)
{
	transfer *item = (transfer *)self;
	const LONG left = InterlockedDecrement(&item->references);
	if (!left) {
		IMFByteStream_Release(&item->stream->face);
		LocalFree(item);
	}
	return (ULONG)left;
}

static IUnknownVtbl transfer_table = {transfer_query, transfer_reference, transfer_release};

static transfer *transfer_of(IMFAsyncCallback *self) { return CONTAINING_RECORD(self, transfer, callback); }

static HRESULT WINAPI work_query(IMFAsyncCallback *self, REFIID iid, void **out)
{
	*out = guid_equal(iid, &IID_IUnknown) || guid_equal(iid, &IID_IMFAsyncCallback) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFAsyncCallback_AddRef(self);
	return S_OK;
}

static ULONG WINAPI work_reference(IMFAsyncCallback *self) { return transfer_reference(&transfer_of(self)->face); }
static ULONG WINAPI work_release(IMFAsyncCallback *self) { return transfer_release(&transfer_of(self)->face); }
static HRESULT WINAPI work_parameters(IMFAsyncCallback *self, DWORD *flags, DWORD *queue) { return E_NOTIMPL; }

static HRESULT WINAPI work_invoke(IMFAsyncCallback *self, IMFAsyncResult *unused)
{
	transfer *item = transfer_of(self);
	IMFAsyncResult *result = item->result;
	IMFByteStream *stream = &item->stream->face;
	item->result = NULL;
	IMFAsyncResult_SetStatus(result, item->write ? IMFByteStream_Write(stream, item->bytes, item->size, &item->done) :
		IMFByteStream_Read(stream, item->bytes, item->size, &item->done));
	MFInvokeCallback(result);
	IMFAsyncResult_Release(result);
	return S_OK;
}

static IMFAsyncCallbackVtbl work_table = {work_query, work_reference, work_release, work_parameters, work_invoke};
