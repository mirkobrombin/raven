/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: media events and the queues that hand them out. */
#include "mfplat.h"

/* Events ----------------------------------------------------------------------------------------------------- */

typedef struct {
	IMFMediaEvent face;
	IMFAttributes *attributes;
	LONG references;
	MediaEventType type;
	GUID extended;
	HRESULT status;
	PROPVARIANT value;
} media_event;

FORWARD_ATTRIBUTES(event, IMFMediaEvent, media_event)

static HRESULT WINAPI event_query(IMFMediaEvent *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!guid_equal(iid, &IID_IUnknown) && !guid_equal(iid, &IID_IMFAttributes) && !guid_equal(iid, &IID_IMFMediaEvent))
		return E_NOINTERFACE;
	*out = self;
	IMFMediaEvent_AddRef(self);
	return S_OK;
}

static ULONG WINAPI event_reference(IMFMediaEvent *self) { return (ULONG)InterlockedIncrement(&((media_event *)self)->references); }

static ULONG WINAPI event_release(IMFMediaEvent *self)
{
	media_event *event = (media_event *)self;
	const LONG left = InterlockedDecrement(&event->references);
	if (left)
		return (ULONG)left;
	PropVariantClear(&event->value);
	IMFAttributes_Release(event->attributes);
	LocalFree(event);
	return 0;
}

static HRESULT WINAPI event_type(IMFMediaEvent *self, MediaEventType *out)
{
	*out = ((media_event *)self)->type;
	return S_OK;
}

static HRESULT WINAPI event_extended(IMFMediaEvent *self, GUID *out)
{
	*out = ((media_event *)self)->extended;
	return S_OK;
}

static HRESULT WINAPI event_status(IMFMediaEvent *self, HRESULT *out)
{
	*out = ((media_event *)self)->status;
	return S_OK;
}

static HRESULT WINAPI event_value(IMFMediaEvent *self, PROPVARIANT *out) { return PropVariantCopy(out, &((media_event *)self)->value); }

static IMFMediaEventVtbl event_table = {
	event_query, event_reference, event_release, ATTRIBUTE_METHODS(event), event_type, event_extended, event_status, event_value
};

__declspec(dllexport) HRESULT WINAPI MFCreateMediaEvent(MediaEventType type, REFGUID extended, HRESULT code, const PROPVARIANT *value, IMFMediaEvent **out)
{
	media_event *event;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(event = LocalAlloc(LPTR, sizeof *event)))
		return E_OUTOFMEMORY;
	status = MFCreateAttributes(&event->attributes, 0);
	if (SUCCEEDED(status) && value && FAILED(status = PropVariantCopy(&event->value, value)))
		IMFAttributes_Release(event->attributes);
	if (FAILED(status)) {
		LocalFree(event);
		return status;
	}
	event->face.lpVtbl = &event_table;
	event->references = 1;
	event->type = type;
	if (extended)
		event->extended = *extended;
	event->status = code;
	*out = &event->face;
	return S_OK;
}

/* Queues ----------------------------------------------------------------------------------------------------- */
