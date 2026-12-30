/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * A recording as programs that capture make it: pictures packed by the filter that stands for an installed codec, in an AVI file longer than
 * the first index can hold. The exit code names the first check that failed. */
#define INITGUID
#define COBJMACROS
#define NO_DSHOW_STRSAFE
#include <windows.h>
#include <cguid.h>
#include <dshow.h>
#include <vfw.h>

enum { WIDTH = 64, HEIGHT = 48, FRAMES = 20, FRAME_TIME = 400000 };

/* ---- a pin that hands on what the test makes, which its filter owns ---- */

static const AM_MEDIA_TYPE *given_type;
static IBaseFilter *owner;

static HRESULT WINAPI pin_query(IPin *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IPin) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI pin_count(IPin *self) { return (void)self, 2; }
static HRESULT WINAPI pin_connect(IPin *self, IPin *peer, const AM_MEDIA_TYPE *type) { return (void)self, (void)peer, (void)type, E_NOTIMPL; }
static HRESULT WINAPI pin_plain(IPin *self) { return (void)self, S_OK; }
static HRESULT WINAPI pin_peer(IPin *self, IPin **out) { return (void)self, *out = NULL, VFW_E_NOT_CONNECTED; }
static HRESULT WINAPI pin_type(IPin *self, AM_MEDIA_TYPE *out)
{
	(void)self;
	*out = *given_type;
	if ((out->pbFormat = CoTaskMemAlloc(given_type->cbFormat)))
		memcpy(out->pbFormat, given_type->pbFormat, given_type->cbFormat);
	return S_OK;
}
static HRESULT WINAPI pin_info(IPin *self, PIN_INFO *out)
{
	(void)self;
	ZeroMemory(out, sizeof *out);
	out->dir = PINDIR_OUTPUT;
	out->pFilter = owner;
	IBaseFilter_AddRef(owner);
	return S_OK;
}
static HRESULT WINAPI pin_direction(IPin *self, PIN_DIRECTION *out) { return (void)self, *out = PINDIR_OUTPUT, S_OK; }
static HRESULT WINAPI pin_id(IPin *self, LPWSTR *out) { return (void)self, *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI pin_accepts(IPin *self, const AM_MEDIA_TYPE *type) { return (void)self, (void)type, S_OK; }
static HRESULT WINAPI pin_types(IPin *self, IEnumMediaTypes **out) { return (void)self, *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI pin_inside(IPin *self, IPin **pins, ULONG *count) { return (void)self, (void)pins, (void)count, E_NOTIMPL; }
static HRESULT WINAPI pin_segment(IPin *self, REFERENCE_TIME start, REFERENCE_TIME stop, double rate) { return (void)self, (void)start, (void)stop, (void)rate, S_OK; }
static IPinVtbl source_table = {pin_query, pin_count, pin_count, pin_connect, pin_connect, pin_plain, pin_peer, pin_type, pin_info, pin_direction, pin_id,
	pin_accepts, pin_types, pin_inside, pin_plain, pin_plain, pin_plain, pin_segment};
static IPin source = {&source_table};

/* ---- filters ---- */

static IPin *pin_of(IBaseFilter *filter, PIN_DIRECTION wanted)
{
	IEnumPins *pins;
	IPin *pin;
	if (FAILED(IBaseFilter_EnumPins(filter, &pins)))
		return NULL;
	while (IEnumPins_Next(pins, 1, &pin, NULL) == S_OK) {
		PIN_DIRECTION direction;
		IPin_QueryDirection(pin, &direction);
		if (direction == wanted) {
			IEnumPins_Release(pins);
			return pin;
		}
		IPin_Release(pin);
	}
	IEnumPins_Release(pins);
	return NULL;
}

static BOOL join(IBaseFilter *from, IBaseFilter *to)
{
	IPin *const out = pin_of(from, PINDIR_OUTPUT), *const in = pin_of(to, PINDIR_INPUT);
	const BOOL joined = out && in && SUCCEEDED(IPin_Connect(out, in, NULL));
	if (out)
		IPin_Release(out);
	if (in)
		IPin_Release(in);
	return joined;
}
