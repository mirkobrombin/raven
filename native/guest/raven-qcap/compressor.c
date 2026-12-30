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

static HRESULT compressor_begin(converter *self)
{
	compressor *const mine = (compressor *)self;
	const AM_MEDIA_TYPE *const in = &input_of(self)->type, *const out = &output_of(self)->type;
	const VIDEOINFOHEADER *const video = (const VIDEOINFOHEADER *)in->pbFormat;
	const ULONG size = out->cbFormat - (ULONG)((BYTE *)header_of(out) - out->pbFormat);
	if (!(mine->packed = LocalAlloc(LPTR, size)))
		return E_OUTOFMEMORY;
	memcpy(mine->packed, header_of(out), size);
	mine->chosen_quality = mine->quality < 0 ? codec_value(mine, ICM_GETDEFAULTQUALITY, ICQUALITY_HIGH) : (DWORD)(mine->quality * ICQUALITY_HIGH);
	mine->every = mine->key_rate < 0 ? (LONG)codec_value(mine, ICM_GETDEFAULTKEYFRAMERATE, 0) : mine->key_rate;
	mine->frame = mine->last_key = 0;
	ICCOMPRESSFRAMES frames = {.lpbiOutput = mine->packed, .lpbiInput = header_of(in), .lQuality = (LONG)mine->chosen_quality, .lKeyRate = mine->every,
		.dwRate = 10000000, .dwScale = video->AvgTimePerFrame > 0 ? (DWORD)video->AvgTimePerFrame : 333333};
	/* A codec need not know this message. */
	ICSendMessage(mine->codec, ICM_COMPRESS_FRAMES_INFO, (DWORD_PTR)&frames, sizeof frames);
	if (ICCompressBegin(mine->codec, header_of(in), mine->packed) != ICERR_OK) {
		LocalFree(mine->packed);
		mine->packed = NULL;
		return E_FAIL;
	}
	/* A codec that stores only what changed, and does not keep the picture before itself, is given it as it looks unpacked. */
	if ((mine->about.dwFlags & (VIDCF_TEMPORAL | VIDCF_FASTTEMPORALC)) == VIDCF_TEMPORAL && ICDecompressBegin(mine->codec, mine->packed, header_of(in)) == ICERR_OK &&
		!(mine->before = LocalAlloc(LPTR, max(size_of_lines(header_of(in)->biWidth, header_of(in)->biHeight, header_of(in)->biBitCount), 1))))
		ICDecompressEnd(mine->codec);
	return S_OK;
}

/* Whether the next picture is a whole one, which can be unpacked without those before it. */
static BOOL is_whole(compressor *self)
{
	const BOOL alone = !(self->about.dwFlags & VIDCF_TEMPORAL) || (!(self->about.dwFlags & VIDCF_FASTTEMPORALC) && !self->before);
	return alone || !self->frame || InterlockedCompareExchange(&self->whole, -1, self->frame) == self->frame ||
		(self->every > 0 && self->frame - self->last_key >= self->every);
}

static HRESULT pack(compressor *self, IMediaSample *sample, IMediaSample *next)
{
	BITMAPINFOHEADER *const from = header_of(&input_of(&self->base)->type);
	const BOOL whole = is_whole(self);
	DWORD chunk = 0, flags = 0;
	BYTE *bytes, *out;
	HRESULT status = IMediaSample_GetPointer(sample, &bytes);
	if (FAILED(status) || FAILED(status = IMediaSample_GetPointer(next, &out)))
		return status;
	self->packed->biSizeImage = (DWORD)IMediaSample_GetSize(next);
	if (ICCompress(self->codec, whole ? ICCOMPRESS_KEYFRAME : 0, self->packed, out, from, bytes, &chunk, &flags, self->frame, 0, self->chosen_quality,
		whole || !self->before ? NULL : from, whole ? NULL : self->before) != ICERR_OK)
		return E_FAIL;
	if (self->before && ICDecompress(self->codec, 0, self->packed, out, from, self->before) != ICERR_OK)
		return E_FAIL;
	if (whole)
		self->last_key = self->frame;
	++self->frame;
	IMediaSample_SetSyncPoint(next, whole || (flags & AVIIF_KEYFRAME));
	return IMediaSample_SetActualDataLength(next, (LONG)self->packed->biSizeImage);
}

/* The picture goes out with the times it came with. */
static HRESULT compressor_convert(converter *self, IMediaSample *sample)
{
	REFERENCE_TIME start, stop;
	IMediaSample *next;
	HRESULT status = take_output(self, &next);
	if (FAILED(status))
		return status;
	if (SUCCEEDED(status = pack((compressor *)self, sample, next))) {
		const HRESULT timed = IMediaSample_GetTime(sample, &start, &stop);
		IMediaSample_SetTime(next, SUCCEEDED(timed) ? &start : NULL, timed == S_OK ? &stop : NULL);
		IMediaSample_SetPreroll(next, IMediaSample_IsPreroll(sample) == S_OK);
		IMediaSample_SetDiscontinuity(next, IMediaSample_IsDiscontinuity(sample) == S_OK);
		status = deliver(output_of(self), next);
	}
	IMediaSample_Release(next);
	return status;
}

/* ---- IAMVfwCompressDialogs: the codec's own settings ---- */

static HRESULT codec_ready(const compressor *self) { return !self->codec ? E_UNEXPECTED : self->base.filter.state != State_Stopped ? VFW_E_NOT_STOPPED : S_OK; }

static HRESULT WINAPI dialogs_show(IAMVfwCompressDialogs *self, int which, HWND window)
{
	const compressor *const mine = of_dialogs(self);
	const HRESULT status = codec_ready(mine);
	if (!mine->codec)
		return status;
	switch (which) {
	case VfwCompressDialog_QueryConfig:
		return ICQueryConfigure(mine->codec) ? S_OK : S_FALSE;
	case VfwCompressDialog_QueryAbout:
		return ICQueryAbout(mine->codec) ? S_OK : S_FALSE;
	case VfwCompressDialog_Config:
		return FAILED(status) ? status : ICConfigure(mine->codec, window) == ICERR_OK ? S_OK : E_FAIL;
	case VfwCompressDialog_About:
		return ICAbout(mine->codec, window) == ICERR_OK ? S_OK : E_FAIL;
	default:
		return E_INVALIDARG;
	}
}

/* Without a place for it the state only says how large it is. */
static HRESULT WINAPI dialogs_state(IAMVfwCompressDialogs *self, void *state, int *size)
{
	const compressor *const mine = of_dialogs(self);
	if (!size)
		return E_POINTER;
	if (!mine->codec)
		return E_UNEXPECTED;
	const LRESULT done = ICSendMessage(mine->codec, ICM_GETSTATE, (DWORD_PTR)state, state ? *size : 0);
	if (done < 0)
		return E_FAIL;
	if (!state)
		*size = (int)done;
	return S_OK;
}

static HRESULT WINAPI dialogs_set_state(IAMVfwCompressDialogs *self, void *state, int size)
{
	const compressor *const mine = of_dialogs(self);
	const HRESULT status = codec_ready(mine);
	if (FAILED(status))
		return status;
	return ICSendMessage(mine->codec, ICM_SETSTATE, (DWORD_PTR)state, size) > 0 || !state ? S_OK : E_FAIL;
}

static HRESULT WINAPI dialogs_send(IAMVfwCompressDialogs *self, int message, LONG first, LONG second)
{
	const compressor *const mine = of_dialogs(self);
	return mine->codec ? (HRESULT)ICSendMessage(mine->codec, message, (DWORD_PTR)first, (DWORD_PTR)second) : E_UNEXPECTED;
}

static IAMVfwCompressDialogsVtbl dialogs_table = {dialogs_query, dialogs_reference, dialogs_release, dialogs_show, dialogs_state, dialogs_set_state, dialogs_send};

/* ---- IAMVideoCompression, on the output pin ---- */

static HRESULT WINAPI settings_set_keys(IAMVideoCompression *self, LONG rate) { return of_settings(self)->key_rate = rate, S_OK; }
static HRESULT WINAPI settings_keys(IAMVideoCompression *self, LONG *out) { return out ? (*out = of_settings(self)->key_rate, S_OK) : E_POINTER; }
static HRESULT WINAPI settings_set_between(IAMVideoCompression *self, LONG frames) { return (void)self, (void)frames, E_NOTIMPL; }
static HRESULT WINAPI settings_between(IAMVideoCompression *self, LONG *out) { return (void)self, out ? E_NOTIMPL : E_POINTER; }

static HRESULT WINAPI settings_set_quality(IAMVideoCompression *self, double quality)
{
	if (quality > 1)
		return E_INVALIDARG;
	of_settings(self)->quality = quality < 0 ? -1 : quality;
	return S_OK;
}

static HRESULT WINAPI settings_quality(IAMVideoCompression *self, double *out) { return out ? (*out = of_settings(self)->quality, S_OK) : E_POINTER; }
static HRESULT WINAPI settings_set_window(IAMVideoCompression *self, DWORDLONG size) { return (void)self, (void)size, E_NOTIMPL; }
static HRESULT WINAPI settings_window(IAMVideoCompression *self, DWORDLONG *out) { return (void)self, out ? E_NOTIMPL : E_POINTER; }

/* The sizes are in bytes, and what the codec does by itself goes with what it can do. */
static HRESULT WINAPI settings_about(IAMVideoCompression *self, LPWSTR version, int *version_size, LPWSTR description, int *description_size, LONG *keys, LONG *between,
	double *quality, LONG *can)
{
	const compressor *const mine = of_settings(self);
	if (!mine->codec)
		return E_UNEXPECTED;
	if (version && version_size)
		lstrcpynW(version, mine->about.szName, *version_size / (int)sizeof(WCHAR));
	if (version_size)
		*version_size = (lstrlenW(mine->about.szName) + 1) * (int)sizeof(WCHAR);
	if (description && description_size)
		lstrcpynW(description, mine->about.szDescription, *description_size / (int)sizeof(WCHAR));
	if (description_size)
		*description_size = (lstrlenW(mine->about.szDescription) + 1) * (int)sizeof(WCHAR);
	if (keys)
		*keys = (LONG)codec_value(mine, ICM_GETDEFAULTKEYFRAMERATE, 0);
	if (between)
		*between = 0;
	if (quality)
		*quality = (double)codec_value(mine, ICM_GETDEFAULTQUALITY, ICQUALITY_HIGH) / ICQUALITY_HIGH;
	if (can)
		*can = (mine->about.dwFlags & VIDCF_QUALITY ? CompressionCaps_CanQuality : 0) | (mine->about.dwFlags & VIDCF_CRUNCH ? CompressionCaps_CanCrunch : 0) |
			(mine->about.dwFlags & VIDCF_TEMPORAL ? CompressionCaps_CanKeyFrame : 0);
	return S_OK;
}

static HRESULT WINAPI settings_make_whole(IAMVideoCompression *self, LONG frame) { return InterlockedExchange(&of_settings(self)->whole, frame), S_OK; }
static HRESULT WINAPI settings_set_size(IAMVideoCompression *self, LONG frame, LONG size) { return (void)self, (void)frame, (void)size, E_NOTIMPL; }

static IAMVideoCompressionVtbl settings_table = {settings_query, settings_reference, settings_release, settings_set_keys, settings_keys, settings_set_between, settings_between,
	settings_set_quality, settings_quality, settings_set_window, settings_window, settings_about, settings_make_whole, settings_set_size};

/* ---- the filter ---- */

static HRESULT compressor_query(converter *self, REFIID iid, void **out)
{
	compressor *const mine = (compressor *)self;
	*out = same(iid, &IID_IPersistPropertyBag) ? (void *)&mine->bag : same(iid, &compress_dialogs) ? (void *)&mine->dialogs : NULL;
	return *out ? reference_compressor(mine), S_OK : E_NOINTERFACE;
}

static HRESULT compressor_query_output(converter *self, REFIID iid, void **out)
{
	compressor *const mine = (compressor *)self;
	*out = same(iid, &IID_IAMVideoCompression) ? &mine->settings : NULL;
	return *out ? reference_compressor(mine), S_OK : E_NOINTERFACE;
}

static void compressor_destroy(converter *self)
{
	if (((compressor *)self)->codec)
		ICClose(((compressor *)self)->codec);
}

static const conversion compression = {.input_name = L"Input", .output_name = L"Output", .takes = compressor_takes, .gives = compressor_gives, .offer = compressor_offer,
	.room = compressor_room, .begin = compressor_begin, .end = compressor_end, .convert = compressor_convert, .query = compressor_query,
	.query_output = compressor_query_output, .destroy = compressor_destroy};

HRESULT new_compressor(REFCLSID identity, IUnknown *outer, REFIID iid, void **out)
{
	compressor *const made = (compressor *)make_converter(sizeof *made, identity, outer, &compression);
	if (!made)
		return E_OUTOFMEMORY;
	made->bag.lpVtbl = &bag_table;
	made->dialogs.lpVtbl = &dialogs_table;
	made->settings.lpVtbl = &settings_table;
	made->key_rate = -1;
	made->quality = -1;
	made->whole = -1;
	return hand_over(&made->base.filter, iid, out);
}
