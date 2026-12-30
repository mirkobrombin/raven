/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven qcap component: the filter that packs pictures with a video codec of the system. The name it was made by says which one, in
 * FccHandler. */
#include "../raven-quartz/convert.h"
#include "qcap.h"
#include <vfw.h>

DEFINE_GUID(compress_dialogs, 0xd8d715a3, 0x6e5e, 0x11d0, 0xb3, 0xf0, 0x00, 0xaa, 0x00, 0x37, 0x61, 0xc5);

typedef struct {
	converter base;
	IPersistPropertyBag bag;
	IAMVfwCompressDialogs dialogs;
	IAMVideoCompression settings;
	HIC codec;
	ICINFO about;
	/* What the program asked for: a negative value leaves it to the codec. */
	LONG key_rate;
	double quality;
	/* While pictures come: the header the codec writes to, the picture before as it looks unpacked, and how far apart whole pictures are. */
	BITMAPINFOHEADER *packed;
	BYTE *before;
	LONG every, frame, last_key;
	DWORD chosen_quality;
	/* A frame that the program wants whole. */
	LONG whole;
} compressor;

static ULONG reference_compressor(compressor *self) { return reference_filter(&self->base.filter); }
static ULONG release_compressor(compressor *self) { return release_filter(&self->base.filter); }
static HRESULT query_compressor(compressor *self, REFIID iid, void **out) { return query_filter(&self->base.filter, iid, out); }
static HRESULT query_settings(compressor *self, REFIID iid, void **out) { return query_pin(output_of(&self->base), iid, out); }
FACE_OF(compressor, IPersistPropertyBag, bag, query_compressor, reference_compressor, release_compressor)
FACE_OF(compressor, IAMVfwCompressDialogs, dialogs, query_compressor, reference_compressor, release_compressor)
FACE_OF(compressor, IAMVideoCompression, settings, query_settings, reference_compressor, release_compressor)

static BITMAPINFOHEADER *header_of(const AM_MEDIA_TYPE *type) { return &((VIDEOINFOHEADER *)type->pbFormat)->bmiHeader; }

static BOOL has_picture(const AM_MEDIA_TYPE *type)
{
	return same(&type->majortype, &MEDIATYPE_Video) && same(&type->formattype, &FORMAT_VideoInfo) && type->pbFormat && type->cbFormat >= sizeof(VIDEOINFOHEADER);
}

/* ---- which codec ---- */

static HRESULT open_codec(compressor *self, DWORD handler)
{
	const HIC codec = ICOpen(ICTYPE_VIDEO, handler, ICMODE_COMPRESS);
	if (!codec)
		return E_FAIL;
	if (self->codec)
		ICClose(self->codec);
	self->codec = codec;
	memset(&self->about, 0, sizeof self->about);
	ICGetInfo(codec, &self->about, sizeof self->about);
	return S_OK;
}

static HRESULT WINAPI bag_class(IPersistPropertyBag *self, CLSID *out) { return (void)self, out ? (*out = CLSID_AVICo, S_OK) : E_POINTER; }
static HRESULT WINAPI bag_new(IPersistPropertyBag *self) { return (void)self, S_OK; }

static HRESULT WINAPI bag_load(IPersistPropertyBag *self, IPropertyBag *from, IErrorLog *log)
{
	compressor *const mine = of_bag(self);
	DWORD handler = mmioFOURCC(' ', ' ', ' ', ' ');
	VARIANT value = {0};
	HRESULT status;
	if (!from)
		return E_POINTER;
	if (input_of(&mine->base)->peer)
		return VFW_E_ALREADY_CONNECTED;
	value.vt = VT_BSTR;
	if (FAILED(status = IPropertyBag_Read(from, L"FccHandler", &value, log)))
		return status;
	for (UINT at = 0; at < 4 && value.bstrVal && value.bstrVal[at]; ++at)
		((char *)&handler)[at] = (char)value.bstrVal[at];
	VariantClear(&value);
	return open_codec(mine, handler);
}
