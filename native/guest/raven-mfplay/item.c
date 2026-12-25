/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Media items: a source with its streams, and what of it is to be played. */
#define INITGUID
#include "mfplay.h"

static const GUID no_kind;

#define ITEM(face) ((item *)(face))

void *grab(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
void drop(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

static HRESULT WINAPI item_query(IMFPMediaItem *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IMFPMediaItem) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFPMediaItem_AddRef(face);
	return S_OK;
}

static ULONG WINAPI item_reference(IMFPMediaItem *face) { return InterlockedIncrement(&ITEM(face)->references); }

static ULONG WINAPI item_release(IMFPMediaItem *face)
{
	item *const self = ITEM(face);
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	for (DWORD index = 0; self->sinks && index < self->count; ++index)
		if (self->sinks[index])
			IUnknown_Release(self->sinks[index]);
	drop(self->sinks);
	if (self->streams)
		IMFPresentationDescriptor_Release(self->streams);
	if (self->source) {
		/* A source the program made is the program's to shut down. */
		if (self->url)
			IMFMediaSource_Shutdown(self->source);
		IMFMediaSource_Release(self->source);
	}
	if (self->object)
		IUnknown_Release(self->object);
	drop(self->url);
	leave_player(self->owner);
	drop(self);
	return 0;
}

static HRESULT WINAPI item_player(IMFPMediaItem *face, IMFPMediaPlayer **out) { return program_player(ITEM(face)->owner, out); }

static HRESULT WINAPI item_url(IMFPMediaItem *face, LPWSTR *out)
{
	const item *const self = ITEM(face);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!self->url)
		return MF_E_NOT_FOUND;
	if (!(*out = CoTaskMemAlloc((lstrlenW(self->url) + 1) * sizeof **out)))
		return E_OUTOFMEMORY;
	lstrcpyW(*out, self->url);
	return S_OK;
}

static HRESULT WINAPI item_object(IMFPMediaItem *face, IUnknown **out)
{
	const item *const self = ITEM(face);
	if (!out)
		return E_POINTER;
	if ((*out = self->object))
		IUnknown_AddRef(*out);
	return *out ? S_OK : MF_E_NOT_FOUND;
}

static HRESULT WINAPI item_user(IMFPMediaItem *face, DWORD_PTR *out)
{
	if (!out)
		return E_POINTER;
	*out = ITEM(face)->user;
	return S_OK;
}

static HRESULT WINAPI item_set_user(IMFPMediaItem *face, DWORD_PTR user)
{
	ITEM(face)->user = user;
	return S_OK;
}

static void put_time(GUID *kind, PROPVARIANT *value, LONGLONG time)
{
	if (kind)
		*kind = no_kind;
	if (!value)
		return;
	PropVariantInit(value);
	if (time) {
		value->vt = VT_I8;
		value->hVal.QuadPart = time;
	}
}

static HRESULT WINAPI item_range(IMFPMediaItem *face, GUID *start_kind, PROPVARIANT *start, GUID *stop_kind, PROPVARIANT *stop)
{
	put_time(start_kind, start, ITEM(face)->start);
	put_time(stop_kind, stop, ITEM(face)->stop);
	return S_OK;
}

/* A place is in hundreds of nanoseconds, as a signed or an unsigned number; without one the item's own end is meant. */
static HRESULT read_time(const GUID *kind, const PROPVARIANT *value, LONGLONG *time)
{
	*time = 0;
	if (!value || value->vt == VT_EMPTY)
		return S_OK;
	if (kind && !IsEqualGUID(kind, &no_kind))
		return E_INVALIDARG;
	if (value->vt != VT_I8 && value->vt != VT_UI8)
		return E_INVALIDARG;
	*time = value->hVal.QuadPart;
	return *time < 0 ? MF_E_OUT_OF_RANGE : S_OK;
}

static HRESULT WINAPI item_set_range(IMFPMediaItem *face, const GUID *start_kind, const PROPVARIANT *start, const GUID *stop_kind, const PROPVARIANT *stop)
{
	item *const self = ITEM(face);
	LONGLONG first, last;
	HRESULT status;
	UINT64 length = 0;
	if (FAILED(status = read_time(start_kind, start, &first)) || FAILED(status = read_time(stop_kind, stop, &last)))
		return status;
	IMFPresentationDescriptor_GetUINT64(self->streams, &MF_PD_DURATION, &length);
	if ((last && last <= first) || (length && ((UINT64)first > length || (UINT64)last > length)))
		return MF_E_OUT_OF_RANGE;
	self->start = first;
	self->stop = last;
	return S_OK;
}

BOOL stream_kind(item *self, DWORD index, GUID *major, BOOL *selected)
{
	IMFStreamDescriptor *stream;
	IMFMediaTypeHandler *handler;
	BOOL known = FALSE;
	if (FAILED(IMFPresentationDescriptor_GetStreamDescriptorByIndex(self->streams, index, selected, &stream)))
		return FALSE;
	if (SUCCEEDED(IMFStreamDescriptor_GetMediaTypeHandler(stream, &handler))) {
		known = SUCCEEDED(IMFMediaTypeHandler_GetMajorType(handler, major));
		IMFMediaTypeHandler_Release(handler);
	}
	IMFStreamDescriptor_Release(stream);
	return known;
}

static HRESULT has(item *self, const GUID *wanted, WINBOOL *any, WINBOOL *chosen)
{
	if (any)
		*any = FALSE;
	if (chosen)
		*chosen = FALSE;
	for (DWORD index = 0; index < self->count; ++index) {
		GUID major;
		BOOL selected;
		if (!stream_kind(self, index, &major, &selected) || !IsEqualGUID(&major, wanted))
			continue;
		if (any)
			*any = TRUE;
		if (chosen && selected)
			*chosen = TRUE;
	}
	return S_OK;
}

static HRESULT WINAPI item_has_video(IMFPMediaItem *face, WINBOOL *any, WINBOOL *chosen) { return has(ITEM(face), &MFMediaType_Video, any, chosen); }
static HRESULT WINAPI item_has_audio(IMFPMediaItem *face, WINBOOL *any, WINBOOL *chosen) { return has(ITEM(face), &MFMediaType_Audio, any, chosen); }

static HRESULT WINAPI item_protected(IMFPMediaItem *face, WINBOOL *out)
{
	if (!out)
		return E_POINTER;
	*out = MFRequireProtectedEnvironment(ITEM(face)->streams) == S_OK;
	return S_OK;
}

static HRESULT WINAPI item_duration(IMFPMediaItem *face, REFGUID kind, PROPVARIANT *out)
{
	const item *const self = ITEM(face);
	UINT64 length;
	if (!out || !kind)
		return E_POINTER;
	if (!IsEqualGUID(kind, &no_kind))
		return E_INVALIDARG;
	PropVariantInit(out);
	if (FAILED(IMFPresentationDescriptor_GetUINT64(self->streams, &MF_PD_DURATION, &length)))
		return MF_E_NOT_AVAILABLE;
	if (self->stop)
		length = self->stop;
	out->vt = VT_UI8;
	out->uhVal.QuadPart = length - self->start;
	return S_OK;
}

static HRESULT WINAPI item_streams(IMFPMediaItem *face, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = ITEM(face)->count;
	return S_OK;
}

static HRESULT WINAPI item_selection(IMFPMediaItem *face, DWORD index, WINBOOL *out)
{
	GUID major;
	if (!out)
		return E_POINTER;
	return index >= ITEM(face)->count ? E_INVALIDARG : stream_kind(ITEM(face), index, &major, out) ? S_OK : MF_E_INVALIDSTREAMNUMBER;
}

static HRESULT WINAPI item_select(IMFPMediaItem *face, DWORD index, WINBOOL enabled)
{
	return index >= ITEM(face)->count ? E_INVALIDARG : enabled ? IMFPresentationDescriptor_SelectStream(ITEM(face)->streams, index) :
		IMFPresentationDescriptor_DeselectStream(ITEM(face)->streams, index);
}

/* What a stream says of itself, or the current format of it does. */
static HRESULT WINAPI item_stream_attribute(IMFPMediaItem *face, DWORD index, REFGUID name, PROPVARIANT *out)
{
	IMFStreamDescriptor *stream;
	IMFMediaTypeHandler *handler;
	IMFMediaType *type;
	WINBOOL selected;
	HRESULT status;
	if (!name || !out)
		return E_POINTER;
	if (FAILED(status = IMFPresentationDescriptor_GetStreamDescriptorByIndex(ITEM(face)->streams, index, &selected, &stream)))
		return status;
	status = IMFStreamDescriptor_GetItem(stream, name, out);
	if (FAILED(status) && SUCCEEDED(IMFStreamDescriptor_GetMediaTypeHandler(stream, &handler))) {
		if (SUCCEEDED(IMFMediaTypeHandler_GetCurrentMediaType(handler, &type))) {
			status = IMFMediaType_GetItem(type, name, out);
			IMFMediaType_Release(type);
		}
		IMFMediaTypeHandler_Release(handler);
	}
	IMFStreamDescriptor_Release(stream);
	return status;
}

static HRESULT WINAPI item_attribute(IMFPMediaItem *face, REFGUID name, PROPVARIANT *out)
{
	return !name || !out ? E_POINTER : IMFPresentationDescriptor_GetItem(ITEM(face)->streams, name, out);
}

static HRESULT WINAPI item_characteristics(IMFPMediaItem *face, MFP_MEDIAITEM_CHARACTERISTICS *out)
{
	static const DWORD pairs[][2] = {{MFMEDIASOURCE_IS_LIVE, MFP_MEDIAITEM_IS_LIVE}, {MFMEDIASOURCE_CAN_SEEK, MFP_MEDIAITEM_CAN_SEEK},
		{MFMEDIASOURCE_CAN_PAUSE, MFP_MEDIAITEM_CAN_PAUSE}, {MFMEDIASOURCE_HAS_SLOW_SEEK, MFP_MEDIAITEM_HAS_SLOW_SEEK}};
	DWORD all = 0;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = 0;
	status = IMFMediaSource_GetCharacteristics(ITEM(face)->source, &all);
	for (int index = 0; index < (int)ARRAYSIZE(pairs); ++index)
		if (all & pairs[index][0])
			*out |= pairs[index][1];
	return status;
}

static HRESULT WINAPI item_sink(IMFPMediaItem *face, DWORD index, IUnknown *sink)
{
	item *const self = ITEM(face);
	if (index >= self->count)
		return E_INVALIDARG;
	if (sink)
		IUnknown_AddRef(sink);
	if (self->sinks[index])
		IUnknown_Release(self->sinks[index]);
	self->sinks[index] = sink;
	return S_OK;
}
