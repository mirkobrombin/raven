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

static HRESULT WINAPI work_query(IMFAsyncCallback *self, REFIID iid, void **out)
{
	*out = guid_equal(iid, &IID_IUnknown) || guid_equal(iid, &IID_IMFAsyncCallback) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFAsyncCallback_AddRef(self);
	return S_OK;
}

static ULONG WINAPI work_reference(IMFAsyncCallback *self) { return opening_reference(&opening_of(self)->face); }
static ULONG WINAPI work_release(IMFAsyncCallback *self) { return opening_release(&opening_of(self)->face); }
static HRESULT WINAPI work_parameters(IMFAsyncCallback *self, DWORD *flags, DWORD *queue) { return E_NOTIMPL; }

static HRESULT WINAPI work_invoke(IMFAsyncCallback *self, IMFAsyncResult *unused)
{
	opening *const item = opening_of(self);
	IMFAsyncResult *const result = item->result;
	HRESULT status = MF_E_OPERATION_CANCELLED;
	item->result = NULL;
	if (!item->cancelled)
		status = item->bytes ? from_bytes(item->bytes, item->flags, &item->type, &item->object) : from_address(item->address, item->flags, &item->type, &item->object);
	IMFAsyncResult_SetStatus(result, status);
	MFInvokeCallback(result);
	IMFAsyncResult_Release(result);
	return S_OK;
}

static IMFAsyncCallbackVtbl work_table = {work_query, work_reference, work_release, work_parameters, work_invoke};

static HRESULT begin(IMFSourceResolver *self, IMFByteStream *bytes, LPCWSTR address, DWORD flags, IUnknown **cookie, IMFAsyncCallback *callback,
	IUnknown *state)
{
	const SIZE_T size = address ? (lstrlenW(address) + 1) * sizeof *address : 0;
	opening *item;
	HRESULT status;
	if (cookie)
		*cookie = NULL;
	if (!callback)
		return E_INVALIDARG;
	if (!(item = LocalAlloc(LPTR, sizeof *item + size)))
		return E_OUTOFMEMORY;
	item->face.lpVtbl = &opening_table;
	item->callback.lpVtbl = &work_table;
	item->references = 1;
	item->flags = flags;
	item->type = MF_OBJECT_INVALID;
	item->owner = self;
	IMFSourceResolver_AddRef(self);
	if ((item->bytes = bytes))
		IMFByteStream_AddRef(bytes);
	if (size)
		memcpy(item->address, address, size);
	if (SUCCEEDED(status = MFCreateAsyncResult(&item->face, callback, state, &item->result))) {
		if (cookie) {
			*cookie = &item->face;
			IUnknown_AddRef(*cookie);
		}
		if (FAILED(status = MFPutWorkItem(MFASYNC_CALLBACK_QUEUE_LONG_FUNCTION, &item->callback, NULL))) {
			IMFAsyncResult_Release(item->result);
			if (cookie) {
				IUnknown_Release(*cookie);
				*cookie = NULL;
			}
		}
	}
	IUnknown_Release(&item->face);
	return status;
}

static HRESULT end(IMFAsyncResult *result, MF_OBJECT_TYPE *type, IUnknown **out)
{
	IUnknown *object;
	HRESULT status;
	if (!result || !type || !out)
		return E_POINTER;
	*type = MF_OBJECT_INVALID;
	*out = NULL;
	if (FAILED(status = IMFAsyncResult_GetObject(result, &object)))
		return status;
	if (object->lpVtbl != &opening_table) {
		status = E_INVALIDARG;
	} else if (SUCCEEDED(status = IMFAsyncResult_GetStatus(result))) {
		*type = ((opening *)object)->type;
		if ((*out = ((opening *)object)->object))
			IUnknown_AddRef(*out);
	}
	IUnknown_Release(object);
	return status;
}

/* ---- the resolver ---- */

static HRESULT WINAPI resolver_query(IMFSourceResolver *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = guid_equal(iid, &IID_IUnknown) || guid_equal(iid, &IID_IMFSourceResolver) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFSourceResolver_AddRef(self);
	return S_OK;
}

static ULONG WINAPI resolver_reference(IMFSourceResolver *self) { return (ULONG)InterlockedIncrement(&((resolver *)self)->references); }

static ULONG WINAPI resolver_release(IMFSourceResolver *self)
{
	const LONG left = InterlockedDecrement(&((resolver *)self)->references);
	if (!left)
		LocalFree(self);
	return (ULONG)left;
}

static HRESULT WINAPI resolver_address(IMFSourceResolver *self, LPCWSTR address, DWORD flags, IPropertyStore *properties, MF_OBJECT_TYPE *type, IUnknown **out)
{
	return address && type && out ? from_address(address, flags, type, out) : E_POINTER;
}

static HRESULT WINAPI resolver_bytes(IMFSourceResolver *self, IMFByteStream *bytes, LPCWSTR address, DWORD flags, IPropertyStore *properties,
	MF_OBJECT_TYPE *type, IUnknown **out)
{
	return bytes && type && out ? from_bytes(bytes, flags, type, out) : E_POINTER;
}

static HRESULT WINAPI resolver_begin_address(IMFSourceResolver *self, LPCWSTR address, DWORD flags, IPropertyStore *properties, IUnknown **cookie,
	IMFAsyncCallback *callback, IUnknown *state)
{
	return address ? begin(self, NULL, address, flags, cookie, callback, state) : E_POINTER;
}

static HRESULT WINAPI resolver_begin_bytes(IMFSourceResolver *self, IMFByteStream *bytes, LPCWSTR address, DWORD flags, IPropertyStore *properties,
	IUnknown **cookie, IMFAsyncCallback *callback, IUnknown *state)
{
	return bytes ? begin(self, bytes, address, flags, cookie, callback, state) : E_POINTER;
}

static HRESULT WINAPI resolver_end(IMFSourceResolver *self, IMFAsyncResult *result, MF_OBJECT_TYPE *type, IUnknown **out) { return end(result, type, out); }

static HRESULT WINAPI resolver_cancel(IMFSourceResolver *self, IUnknown *cookie)
{
	if (!cookie || cookie->lpVtbl != &opening_table)
		return E_INVALIDARG;
	InterlockedExchange(&((opening *)cookie)->cancelled, 1);
	return S_OK;
}

static IMFSourceResolverVtbl resolver_table = {
	resolver_query, resolver_reference, resolver_release, resolver_address, resolver_bytes, resolver_begin_address, resolver_end, resolver_begin_bytes,
	resolver_end, resolver_cancel
};

__declspec(dllexport) HRESULT WINAPI MFCreateSourceResolver(IMFSourceResolver **out)
{
	resolver *made;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(made = LocalAlloc(LPTR, sizeof *made)))
		return E_OUTOFMEMORY;
	made->face.lpVtbl = &resolver_table;
	made->references = 1;
	*out = &made->face;
	return S_OK;
}
