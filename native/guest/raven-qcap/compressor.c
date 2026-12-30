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

static HRESULT WINAPI bag_save(IPersistPropertyBag *self, IPropertyBag *to, BOOL clear, BOOL all)
{
	const compressor *const mine = of_bag(self);
	WCHAR name[5] = {0};
	VARIANT value = {0};
	(void)clear, (void)all;
	if (!to)
		return E_POINTER;
	if (!mine->codec)
		return E_UNEXPECTED;
	for (UINT at = 0; at < 4; ++at)
		name[at] = ((const BYTE *)&mine->about.fccHandler)[at];
	value.vt = VT_BSTR;
	if (!(value.bstrVal = SysAllocString(name)))
		return E_OUTOFMEMORY;
	const HRESULT status = IPropertyBag_Write(to, L"FccHandler", &value);
	VariantClear(&value);
	return status;
}

static IPersistPropertyBagVtbl bag_table = {bag_query, bag_reference, bag_release, bag_class, bag_new, bag_load, bag_save};

/* ---- the types ---- */

static HRESULT compressor_takes(converter *self, const AM_MEDIA_TYPE *type)
{
	const compressor *const mine = (const compressor *)self;
	if (!mine->codec)
		return E_UNEXPECTED;
	return has_picture(type) && ICCompressQuery(mine->codec, header_of(type), NULL) == ICERR_OK ? S_OK : VFW_E_TYPE_NOT_ACCEPTED;
}

static HRESULT compressor_gives(converter *self, const AM_MEDIA_TYPE *type)
{
	const compressor *const mine = (const compressor *)self;
	return has_picture(type) && ICCompressQuery(mine->codec, header_of(&input_of(self)->type), header_of(type)) == ICERR_OK ? S_OK : VFW_E_TYPE_NOT_ACCEPTED;
}

static HRESULT compressor_offer(converter *self, ULONG index, AM_MEDIA_TYPE *out)
{
	compressor *const mine = (compressor *)self;
	const AM_MEDIA_TYPE *const input = &input_of(self)->type;
	const LONG size = index ? 0 : (LONG)ICCompressGetFormatSize(mine->codec, header_of(input));
	BITMAPINFOHEADER *const made = size >= (LONG)sizeof *made ? LocalAlloc(LPTR, size) : NULL;
	HRESULT status = VFW_S_NO_MORE_ITEMS;
	if (made && ICCompressGetFormat(mine->codec, header_of(input), made) == ICERR_OK) {
		GUID subtype = MEDIASUBTYPE_YUY2;
		subtype.Data1 = made->biCompression;
		if (SUCCEEDED(status = picture_type(input, made, &subtype, made + 1, size - sizeof *made, out))) {
			out->bTemporalCompression = (mine->about.dwFlags & VIDCF_TEMPORAL) != 0;
			out->bFixedSizeSamples = FALSE;
			out->lSampleSize = 0;
		}
	}
	LocalFree(made);
	return status;
}

static LONG compressor_room(converter *self)
{
	return (LONG)ICCompressGetSize(((compressor *)self)->codec, header_of(&input_of(self)->type), header_of(&output_of(self)->type));
}

/* ---- the stream ---- */

static DWORD codec_value(const compressor *self, UINT message, DWORD otherwise)
{
	DWORD value = 0;
	return ICSendMessage(self->codec, message, (DWORD_PTR)&value, sizeof value) == ICERR_OK ? value : otherwise;
}

static void compressor_end(converter *self)
{
	compressor *const mine = (compressor *)self;
	if (mine->before)
		ICDecompressEnd(mine->codec);
	ICCompressEnd(mine->codec);
	LocalFree(mine->before);
	LocalFree(mine->packed);
	mine->before = NULL;
	mine->packed = NULL;
}
