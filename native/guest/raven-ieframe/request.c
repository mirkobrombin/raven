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
