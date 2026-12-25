/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The WebBrowser control's requests that carry a body or headers of the program: a bind context whose callback gives them to whoever reads
 * the address. */
#include "browser.h"

typedef struct {
	IBindStatusCallback IBindStatusCallback_iface;
	IHttpNegotiate IHttpNegotiate_iface;
	LONG refs;
	HGLOBAL body;
	DWORD size;
	WCHAR *headers;
} request;

static request *from_callback(IBindStatusCallback *iface)
{
	return CONTAINING_RECORD(iface, request, IBindStatusCallback_iface);
}

static request *from_negotiate(IHttpNegotiate *iface)
{
	return CONTAINING_RECORD(iface, request, IHttpNegotiate_iface);
}

static HRESULT WINAPI callback_query(IBindStatusCallback *iface, REFIID iid, void **out)
{
	request *self = from_callback(iface);
	if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IBindStatusCallback))
		*out = &self->IBindStatusCallback_iface;
	else if (IsEqualIID(iid, &IID_IHttpNegotiate))
		*out = &self->IHttpNegotiate_iface;
	else {
		*out = NULL;
		return E_NOINTERFACE;
	}
	InterlockedIncrement(&self->refs);
	return S_OK;
}

static ULONG WINAPI callback_add_ref(IBindStatusCallback *iface)
{
	return InterlockedIncrement(&from_callback(iface)->refs);
}

static ULONG WINAPI callback_release(IBindStatusCallback *iface)
{
	request *self = from_callback(iface);
	const LONG refs = InterlockedDecrement(&self->refs);
	if (refs)
		return refs;
	if (self->body)
		GlobalFree(self->body);
	HeapFree(GetProcessHeap(), 0, self->headers);
	HeapFree(GetProcessHeap(), 0, self);
	return 0;
}

static HRESULT WINAPI callback_start(IBindStatusCallback *iface, DWORD reserved, IBinding *binding)
{
	return S_OK;
}

static HRESULT WINAPI callback_priority(IBindStatusCallback *iface, LONG *out)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI callback_low_resource(IBindStatusCallback *iface, DWORD reserved)
{
	return S_OK;
}

static HRESULT WINAPI callback_progress(IBindStatusCallback *iface, ULONG progress, ULONG whole, ULONG code, LPCWSTR text)
{
	return S_OK;
}

static HRESULT WINAPI callback_stop(IBindStatusCallback *iface, HRESULT result, LPCWSTR error)
{
	return S_OK;
}

/* The binding is over before the caller goes on, so the page is read whole. */
static HRESULT WINAPI callback_info(IBindStatusCallback *iface, DWORD *flags, BINDINFO *info)
{
	request *self = from_callback(iface);
	const DWORD size = info->cbSize;
	ZeroMemory(info, size);
	info->cbSize = size;
	*flags = 0;
	if (!self->body)
		return S_OK;
	info->dwBindVerb = BINDVERB_POST;
	info->stgmedData.tymed = TYMED_HGLOBAL;
	info->stgmedData.hGlobal = self->body;
	/* The body stays the callback's: the medium is let go of by releasing it. */
	info->stgmedData.pUnkForRelease = (IUnknown *)iface;
	IBindStatusCallback_AddRef(iface);
	info->cbstgmedData = self->size;
	return S_OK;
}

static HRESULT WINAPI callback_data(IBindStatusCallback *iface, DWORD flags, DWORD size, FORMATETC *format, STGMEDIUM *medium)
{
	return S_OK;
}

static HRESULT WINAPI callback_object(IBindStatusCallback *iface, REFIID iid, IUnknown *object)
{
	return S_OK;
}

static const IBindStatusCallbackVtbl callback_vtbl = {
	.QueryInterface = callback_query,
	.AddRef = callback_add_ref,
	.Release = callback_release,
	.OnStartBinding = callback_start,
	.GetPriority = callback_priority,
	.OnLowResource = callback_low_resource,
	.OnProgress = callback_progress,
	.OnStopBinding = callback_stop,
	.GetBindInfo = callback_info,
	.OnDataAvailable = callback_data,
	.OnObjectAvailable = callback_object,
};

static HRESULT WINAPI negotiate_query(IHttpNegotiate *iface, REFIID iid, void **out)
{
	return callback_query(&from_negotiate(iface)->IBindStatusCallback_iface, iid, out);
}

static ULONG WINAPI negotiate_add_ref(IHttpNegotiate *iface)
{
	return callback_add_ref(&from_negotiate(iface)->IBindStatusCallback_iface);
}

static ULONG WINAPI negotiate_release(IHttpNegotiate *iface)
{
	return callback_release(&from_negotiate(iface)->IBindStatusCallback_iface);
}

static HRESULT WINAPI negotiate_begin(IHttpNegotiate *iface, LPCWSTR address, LPCWSTR headers, DWORD reserved, LPWSTR *more)
{
	const request *self = from_negotiate(iface);
	*more = NULL;
	if (!self->headers)
		return S_OK;
	*more = CoTaskMemAlloc((lstrlenW(self->headers) + 1) * sizeof(WCHAR));
	if (!*more)
		return E_OUTOFMEMORY;
	lstrcpyW(*more, self->headers);
	return S_OK;
}

static HRESULT WINAPI negotiate_answer(IHttpNegotiate *iface, DWORD code, LPCWSTR headers, LPCWSTR sent, LPWSTR *more)
{
	if (more)
		*more = NULL;
	return S_OK;
}

static const IHttpNegotiateVtbl negotiate_vtbl = {
	.QueryInterface = negotiate_query,
	.AddRef = negotiate_add_ref,
	.Release = negotiate_release,
	.BeginningTransaction = negotiate_begin,
	.OnResponse = negotiate_answer,
};

static const VARIANT *plain(const VARIANT *value)
{
	while (value && V_VT(value) == (VT_BYREF | VT_VARIANT))
		value = V_VARIANTREF(value);
	return value;
}

/* S_FALSE and no context when the program gives neither a body nor headers. */
HRESULT request_context(const VARIANT *data, const VARIANT *headers, IBindCtx **out)
{
	SAFEARRAY *bytes = NULL;
	const WCHAR *lines = NULL;
	*out = NULL;
	data = plain(data);
	headers = plain(headers);
	if (data && V_VT(data) == (VT_ARRAY | VT_UI1))
		bytes = V_ARRAY(data);
	else if (data && V_VT(data) == (VT_ARRAY | VT_UI1 | VT_BYREF))
		bytes = *V_ARRAYREF(data);
	if (headers && V_VT(headers) == VT_BSTR)
		lines = V_BSTR(headers);
	else if (headers && V_VT(headers) == (VT_BSTR | VT_BYREF))
		lines = *V_BSTRREF(headers);
	if (bytes && (SafeArrayGetDim(bytes) != 1 || !bytes->rgsabound[0].cElements))
		bytes = NULL;
	if (!bytes && (!lines || !*lines))
		return S_FALSE;

	request *self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*self));
	if (!self)
		return E_OUTOFMEMORY;
	self->IBindStatusCallback_iface.lpVtbl = &callback_vtbl;
	self->IHttpNegotiate_iface.lpVtbl = &negotiate_vtbl;
	self->refs = 1;
	HRESULT status = S_OK;
	void *from = NULL;
	if (bytes && SUCCEEDED(status = SafeArrayAccessData(bytes, &from))) {
		self->size = bytes->rgsabound[0].cElements;
		self->body = GlobalAlloc(GMEM_FIXED, self->size);
		if (self->body)
			CopyMemory(self->body, from, self->size);
		else
			status = E_OUTOFMEMORY;
		SafeArrayUnaccessData(bytes);
	}
	if (SUCCEEDED(status) && lines && *lines) {
		self->headers = HeapAlloc(GetProcessHeap(), 0, (lstrlenW(lines) + 1) * sizeof(WCHAR));
		if (self->headers)
			lstrcpyW(self->headers, lines);
		else
			status = E_OUTOFMEMORY;
	}
	if (SUCCEEDED(status))
		status = CreateAsyncBindCtx(0, &self->IBindStatusCallback_iface, NULL, out);
	callback_release(&self->IBindStatusCallback_iface);
	return status;
}
