/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: the source resolver, which makes a media source from an address or a byte stream. */
#include "mfplat.h"

typedef struct {
	IMFSourceResolver face;
	LONG references;
} resolver;

/* One thing being opened on another thread. It is the object of the result the program gets, and its cookie to give up. */
typedef struct {
	IUnknown face;
	IMFAsyncCallback callback;
	LONG references;
	IMFSourceResolver *owner;
	IMFAsyncResult *result;
	IMFByteStream *bytes;
	DWORD flags;
	MF_OBJECT_TYPE type;
	IUnknown *object;
	volatile LONG cancelled;
	WCHAR address[];
} opening;

/* ---- opening ---- */

static HRESULT from_bytes(IMFByteStream *bytes, DWORD flags, MF_OBJECT_TYPE *type, IUnknown **out)
{
	IMFMediaSource *source;
	HRESULT status;
	*type = MF_OBJECT_INVALID;
	*out = NULL;
	if (!(flags & MF_RESOLUTION_MEDIASOURCE)) {
		if (!(flags & MF_RESOLUTION_BYTESTREAM))
			return E_INVALIDARG;
		*type = MF_OBJECT_BYTESTREAM;
		*out = (IUnknown *)bytes;
		IUnknown_AddRef(*out);
		return S_OK;
	}
	if (SUCCEEDED(status = open_source(bytes, &source))) {
		*type = MF_OBJECT_MEDIASOURCE;
		*out = (IUnknown *)source;
	}
	return status;
}

/* Addresses of files and plain paths. */
static HRESULT from_address(LPCWSTR address, DWORD flags, MF_OBJECT_TYPE *type, IUnknown **out)
{
	const BOOL writes = (flags & MF_RESOLUTION_WRITE) != 0;
	IMFByteStream *bytes;
	HRESULT status;
	*type = MF_OBJECT_INVALID;
	*out = NULL;
	status = MFCreateFile(writes ? MF_ACCESSMODE_READWRITE : MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE, address, &bytes);
	if (FAILED(status))
		return status == E_INVALIDARG ? MF_E_UNSUPPORTED_SCHEME : status;
	status = from_bytes(bytes, flags, type, out);
	IMFByteStream_Release(bytes);
	return status;
}

static HRESULT WINAPI opening_query(IUnknown *self, REFIID iid, void **out)
{
	*out = guid_equal(iid, &IID_IUnknown) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IUnknown_AddRef(self);
	return S_OK;
}

static ULONG WINAPI opening_reference(IUnknown *self) { return (ULONG)InterlockedIncrement(&((opening *)self)->references); }

static ULONG WINAPI opening_release(IUnknown *self)
{
	opening *const item = (opening *)self;
	const LONG left = InterlockedDecrement(&item->references);
	if (left)
		return (ULONG)left;
	if (item->object)
		IUnknown_Release(item->object);
	if (item->bytes)
		IMFByteStream_Release(item->bytes);
	IMFSourceResolver_Release(item->owner);
	LocalFree(item);
	return 0;
}

static IUnknownVtbl opening_table = {opening_query, opening_reference, opening_release};

static opening *opening_of(IMFAsyncCallback *self) { return CONTAINING_RECORD(self, opening, callback); }
