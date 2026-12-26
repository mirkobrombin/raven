/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The filters of DirectShow that change a stream: sound through the codecs of the system, pictures through its video codecs, and the one that
 * turns the colours of plain pictures into others. Their pins, the types they take and give, and what comes out. */
#define INITGUID
#define COBJMACROS
#define NO_DSHOW_STRSAFE
#include <windows.h>
#include <cguid.h>
#include <mmreg.h>
#include <dshow.h>
#include <dvdmedia.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "converter_filters_answers.inc"
#endif

DEFINE_GUID(class_sound, 0x6a08cf80, 0x0e18, 0x11cf, 0xa2, 0x4d, 0x00, 0x20, 0xaf, 0xd7, 0x97, 0x67);
DEFINE_GUID(class_pictures, 0xcf49d4e0, 0x1115, 0x11ce, 0xb0, 0x3a, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70);
DEFINE_GUID(class_colours, 0x1643e180, 0x90f5, 0x11ce, 0x97, 0xd5, 0x00, 0xaa, 0x00, 0x55, 0x59, 0x5a);
DEFINE_GUID(kind_cram, 0x4d415243, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71);
DEFINE_GUID(kind_none, 0x31313131, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71);

/* ---- a pin that the filter believes to be connected to ---- */

static const AM_MEDIA_TYPE *given_type;
/* The filter that both pins say they belong to. */
static IBaseFilter *neighbour;

/* Who asks for a type frees its format. */
static void copy_type(AM_MEDIA_TYPE *out, const AM_MEDIA_TYPE *from)
{
	*out = *from;
	out->pUnk = NULL;
	if ((out->pbFormat = CoTaskMemAlloc(from->cbFormat)))
		memcpy(out->pbFormat, from->pbFormat, from->cbFormat);
}

static HRESULT WINAPI pin_query(IPin *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IPin) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI pin_count(IPin *self) { return (void)self, 2; }
static HRESULT WINAPI pin_connect(IPin *self, IPin *peer, const AM_MEDIA_TYPE *type) { return (void)self, (void)peer, (void)type, E_NOTIMPL; }
static HRESULT WINAPI pin_disconnect(IPin *self) { return (void)self, S_OK; }
static HRESULT WINAPI pin_peer(IPin *self, IPin **out) { return (void)self, *out = NULL, VFW_E_NOT_CONNECTED; }
static HRESULT WINAPI pin_type(IPin *self, AM_MEDIA_TYPE *out) { return (void)self, copy_type(out, given_type), S_OK; }
static HRESULT WINAPI pin_direction(IPin *self, PIN_DIRECTION *out) { return (void)self, *out = PINDIR_OUTPUT, S_OK; }
static HRESULT WINAPI pin_id(IPin *self, LPWSTR *out) { return (void)self, *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI pin_accepts(IPin *self, const AM_MEDIA_TYPE *type) { return (void)self, (void)type, S_OK; }
static HRESULT WINAPI pin_types(IPin *self, IEnumMediaTypes **out) { return (void)self, *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI pin_inside(IPin *self, IPin **pins, ULONG *count) { return (void)self, (void)pins, (void)count, E_NOTIMPL; }
static HRESULT WINAPI pin_plain(IPin *self) { return (void)self, S_OK; }
static HRESULT WINAPI pin_segment(IPin *self, REFERENCE_TIME start, REFERENCE_TIME stop, double rate) { return (void)self, (void)start, (void)stop, (void)rate, S_OK; }

static HRESULT WINAPI pin_info(IPin *self, PIN_INFO *out)
{
	(void)self;
	ZeroMemory(out, sizeof *out);
	out->dir = PINDIR_OUTPUT;
	out->pFilter = neighbour;
	IBaseFilter_AddRef(neighbour);
	return S_OK;
}

static HRESULT WINAPI sink_info(IPin *self, PIN_INFO *out)
{
	pin_info(self, out);
	out->dir = PINDIR_INPUT;
	return S_OK;
}

static IPinVtbl source_table = {pin_query, pin_count, pin_count, pin_connect, pin_connect, pin_disconnect, pin_peer, pin_type, pin_info, pin_direction, pin_id,
	pin_accepts, pin_types, pin_inside, pin_plain, pin_plain, pin_plain, pin_segment};
static IPin source = {&source_table};

/* ---- the pin behind the filter, which writes down what it gets ---- */

static UINT sum_of(const BYTE *bytes, LONG size)
{
	UINT sum = 2166136261u;
	for (LONG at = 0; at < size; ++at)
		sum = (sum ^ bytes[at]) * 16777619u;
	return sum;
}

static void tell_type(const AM_MEDIA_TYPE *type);
static IPin sink;
static IMemInputPin sink_memory;
static AM_MEDIA_TYPE sink_type;
