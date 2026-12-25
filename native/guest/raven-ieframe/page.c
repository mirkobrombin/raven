/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The page of the WebBrowser control: the document of the HTML component in the control's window. The control is its container: it gives the
 * page the place, answers for the browser, passes what the control's host offers and hears how the page is coming along. */
#include "browser.h"

struct page {
	IOleClientSite IOleClientSite_iface;
	IOleInPlaceSite IOleInPlaceSite_iface;
	IOleInPlaceFrame IOleInPlaceFrame_iface;
	IOleCommandTarget IOleCommandTarget_iface;
	IServiceProvider IServiceProvider_iface;
	IPropertyNotifySink IPropertyNotifySink_iface;
	IDispatch IDispatch_iface;
	LONG refs;
	/* NULL when the control has gone on to another page. */
	browser *control;
	IUnknown *document;
	IConnectionPoint *point;
	DWORD cookie;
	BOOL opening;
};

static HRESULT query(page *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IOleClientSite))
		*out = &self->IOleClientSite_iface;
	else if (IsEqualIID(iid, &IID_IOleInPlaceSite) || IsEqualIID(iid, &IID_IOleWindow))
		*out = &self->IOleInPlaceSite_iface;
	else if (IsEqualIID(iid, &IID_IOleInPlaceFrame) || IsEqualIID(iid, &IID_IOleInPlaceUIWindow))
		*out = &self->IOleInPlaceFrame_iface;
	else if (IsEqualIID(iid, &IID_IOleCommandTarget))
		*out = &self->IOleCommandTarget_iface;
	else if (IsEqualIID(iid, &IID_IServiceProvider))
		*out = &self->IServiceProvider_iface;
	else if (IsEqualIID(iid, &IID_IPropertyNotifySink))
		*out = &self->IPropertyNotifySink_iface;
	else if (IsEqualIID(iid, &IID_IDispatch))
		*out = &self->IDispatch_iface;
	/* How the page looks and what it may do is between the page and the control's host. */
	else if (self->control && (IsEqualIID(iid, &IID_IDocHostUIHandler) || IsEqualIID(iid, &IID_IDocHostShowUI)))
		return host_interface(self->control, iid, out);
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&self->refs);
	return S_OK;
}

static ULONG release(page *self)
{
	const LONG refs = InterlockedDecrement(&self->refs);
	if (!refs)
		HeapFree(GetProcessHeap(), 0, self);
	return refs;
}

#define FACE(type, prefix) \
	static page *from_##prefix(type *iface) \
	{ \
		return CONTAINING_RECORD(iface, page, type##_iface); \
	} \
	static HRESULT WINAPI prefix##_query(type *iface, REFIID iid, void **out) \
	{ \
		return query(from_##prefix(iface), iid, out); \
	} \
	static ULONG WINAPI prefix##_add_ref(type *iface) \
	{ \
		return InterlockedIncrement(&from_##prefix(iface)->refs); \
	} \
	static ULONG WINAPI prefix##_release(type *iface) \
	{ \
		return release(from_##prefix(iface)); \
	}

FACE(IOleClientSite, site)
FACE(IOleInPlaceSite, place)
FACE(IOleInPlaceFrame, frame)
FACE(IOleCommandTarget, target)
FACE(IServiceProvider, services)
FACE(IPropertyNotifySink, notify)
FACE(IDispatch, ambient)

static HRESULT WINAPI site_save(IOleClientSite *iface)
{
	return S_OK;
}

static HRESULT WINAPI site_moniker(IOleClientSite *iface, DWORD assign, DWORD which, IMoniker **out)
{
	*out = NULL;
	return E_NOTIMPL;
}
