/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the filter that unpacks pictures with the video codecs of the system. */
#include "convert.h"
#include <vfw.h>

typedef struct {
	converter base;
	HIC codec;
	/* The picture so far, which most packed ones only change. */
	BYTE *shown;
	/* Something is missing, so nothing is shown before the next whole picture. */
	BOOL lost;
} pictures;

static BITMAPINFOHEADER *header_of(const AM_MEDIA_TYPE *type) { return &((VIDEOINFOHEADER *)type->pbFormat)->bmiHeader; }

static BOOL has_picture(const AM_MEDIA_TYPE *type)
{
	return same(&type->majortype, &MEDIATYPE_Video) && same(&type->formattype, &FORMAT_VideoInfo) && type->pbFormat && type->cbFormat >= sizeof(VIDEOINFOHEADER);
}

/* The subtype says the same as the header, but for pictures packed by lines, which go as plain ones. */
static BOOL is_named(const AM_MEDIA_TYPE *type)
{
	const BITMAPINFOHEADER *const header = header_of(type);
	GUID named = MEDIASUBTYPE_YUY2;
	named.Data1 = header->biCompression;
	return header->biCompression == BI_RLE8 ? same(&type->subtype, &MEDIASUBTYPE_RGB8) || same(&type->subtype, &named) :
		header->biCompression == BI_RLE4 ? same(&type->subtype, &MEDIASUBTYPE_RGB4) || same(&type->subtype, &named) : same(&type->subtype, &named);
}

static HRESULT find_codec(const AM_MEDIA_TYPE *type, HIC *out)
{
	*out = NULL;
	if (!has_picture(type) || header_of(type)->biCompression == BI_RGB || header_of(type)->biCompression == BI_BITFIELDS || !is_named(type))
		return VFW_E_TYPE_NOT_ACCEPTED;
	*out = ICLocate(ICTYPE_VIDEO, header_of(type)->biCompression, header_of(type), NULL, ICMODE_DECOMPRESS);
	return *out ? S_OK : VFW_E_NO_DECOMPRESSOR;
}

static HRESULT pictures_takes(converter *self, const AM_MEDIA_TYPE *type)
{
	HIC codec;
	const HRESULT status = find_codec(type, &codec);
	(void)self;
	if (codec)
		ICClose(codec);
	return status;
}

static HRESULT pictures_joined(converter *self) { return find_codec(&input_of(self)->type, &((pictures *)self)->codec); }

static void pictures_left(converter *self)
{
	pictures *const mine = (pictures *)self;
	if (mine->codec)
		ICClose(mine->codec);
	mine->codec = NULL;
}

/* ---- the output ---- */

static HRESULT pictures_gives(converter *self, const AM_MEDIA_TYPE *type)
{
	pictures *const mine = (pictures *)self;
	if (has_picture(type) && !ICDecompressQuery(mine->codec, header_of(&input_of(self)->type), header_of(type)))
		return S_OK;
	return same(&type->subtype, &MEDIASUBTYPE_CLJR) ? VFW_E_INVALIDMEDIATYPE : VFW_E_TYPE_NOT_ACCEPTED;
}

static const GUID *plain_subtype(const BITMAPINFOHEADER *header, const DWORD *masks)
{
	if (header->biCompression == BI_BITFIELDS)
		return header->biBitCount == 32 ? &MEDIASUBTYPE_RGB32 : masks[1] == 0x7e0 ? &MEDIASUBTYPE_RGB565 : &MEDIASUBTYPE_RGB555;
	return header->biBitCount == 32 ? &MEDIASUBTYPE_RGB32 : header->biBitCount == 24 ? &MEDIASUBTYPE_RGB24 : header->biBitCount == 16 ? &MEDIASUBTYPE_RGB555 :
		header->biBitCount == 8 ? &MEDIASUBTYPE_RGB8 : header->biBitCount == 4 ? &MEDIASUBTYPE_RGB4 : &MEDIASUBTYPE_RGB1;
}

/* What the codec gives by itself. */
static HRESULT offer_own(pictures *self, AM_MEDIA_TYPE *out)
{
	const AM_MEDIA_TYPE *const input = &input_of(&self->base)->type;
	const LONG size = ICDecompressGetFormatSize(self->codec, header_of(input));
	BITMAPINFOHEADER *const own = size >= (LONG)sizeof *own ? LocalAlloc(LPTR, size + 1024) : NULL;
	HRESULT status = VFW_S_NO_MORE_ITEMS;
	if (own && (LONG)ICDecompressGetFormat(self->codec, header_of(input), own) >= 0) {
		GUID named = MEDIASUBTYPE_YUY2;
		const BOOL plain = own->biCompression == BI_RGB || own->biCompression == BI_BITFIELDS;
		const ULONG behind = own->biCompression == BI_BITFIELDS ? 3 * sizeof(DWORD) : plain && own->biBitCount == 8 ? 256 * sizeof(RGBQUAD) : 0;
		named.Data1 = own->biCompression;
		if (!own->biSizeImage)
			own->biSizeImage = size_of_lines(own->biWidth, own->biHeight, own->biBitCount);
		if (SUCCEEDED(status = picture_type(input, own, plain ? plain_subtype(own, (const DWORD *)(own + 1)) : &named, own + 1, behind, out))) {
			VIDEOINFOHEADER *const video = (VIDEOINFOHEADER *)out->pbFormat;
			SetRectEmpty(&video->rcSource);
			SetRectEmpty(&video->rcTarget);
		}
	}
	LocalFree(own);
	return status;
}

static DWORD rate_of(LONG size, REFERENCE_TIME time) { return time > 0 ? (DWORD)((LONGLONG)size * 8 * 10000000 / time) : 0; }

static HRESULT pictures_offer(converter *self, ULONG index, AM_MEDIA_TYPE *out)
{
	static const struct {
		const GUID *subtype;
		DWORD compression;
		WORD bits;
	} kinds[] = {
		{&MEDIASUBTYPE_CLJR, MAKEFOURCC('C', 'L', 'J', 'R'), 8}, {&MEDIASUBTYPE_UYVY, MAKEFOURCC('U', 'Y', 'V', 'Y'), 16}, {&MEDIASUBTYPE_YUY2, MAKEFOURCC('Y', 'U', 'Y', '2'), 16},
		{&MEDIASUBTYPE_RGB32, BI_RGB, 32}, {&MEDIASUBTYPE_RGB24, BI_RGB, 24}, {&MEDIASUBTYPE_RGB565, BI_BITFIELDS, 16}, {&MEDIASUBTYPE_RGB555, BI_RGB, 16},
		{&MEDIASUBTYPE_RGB8, BI_RGB, 8}
	};
	static const DWORD masks[] = {0xf800, 0x7e0, 0x1f};
	pictures *const mine = (pictures *)self;
	const AM_MEDIA_TYPE *const input = &input_of(self)->type;
	const BITMAPINFOHEADER *const from = header_of(input);
	struct {
		BITMAPINFOHEADER header;
		RGBQUAD colours[256];
	} made = {0};
	HRESULT status;
	if (index > ARRAYSIZE(kinds))
		return VFW_S_NO_MORE_ITEMS;
	if (index == ARRAYSIZE(kinds))
		status = offer_own(mine, out);
	else {
		ULONG behind = 0;
		made.header = (BITMAPINFOHEADER){.biSize = sizeof made.header, .biWidth = from->biWidth, .biHeight = from->biHeight, .biPlanes = from->biPlanes, .biBitCount = kinds[index].bits,
			.biCompression = kinds[index].compression, .biSizeImage = size_of_lines(from->biWidth, from->biHeight, kinds[index].bits)};
		if (kinds[index].compression == BI_BITFIELDS)
			memcpy(made.colours, masks, behind = sizeof masks);
		else if (kinds[index].bits == 8 && kinds[index].compression == BI_RGB) {
			behind = sizeof made.colours;
			ICDecompressGetPalette(mine->codec, (void *)from, &made.header);
		}
		status = picture_type(input, &made.header, kinds[index].subtype, made.colours, behind, out);
	}
	if (status == S_OK) {
		VIDEOINFOHEADER *const video = (VIDEOINFOHEADER *)out->pbFormat;
		video->dwBitRate = rate_of(video->bmiHeader.biSizeImage, video->AvgTimePerFrame);
		video->dwBitErrorRate = 0;
	}
	return status;
}

static LONG picture_room(const BITMAPINFOHEADER *header)
{
	return header->biSizeImage ? (LONG)header->biSizeImage : size_of_lines(header->biWidth, header->biHeight, header->biBitCount);
}

static LONG pictures_room(converter *self) { return picture_room(header_of(&output_of(self)->type)); }

/* ---- the stream ---- */

static HRESULT pictures_begin(converter *self)
{
	pictures *const mine = (pictures *)self;
	if (!(mine->shown = LocalAlloc(LPTR, max(pictures_room(self), 1))))
		return E_OUTOFMEMORY;
	mine->lost = TRUE;
	if (!ICDecompressBegin(mine->codec, header_of(&input_of(self)->type), header_of(&output_of(self)->type)))
		return S_OK;
	LocalFree(mine->shown);
	mine->shown = NULL;
	return E_FAIL;
}

static void pictures_end(converter *self)
{
	pictures *const mine = (pictures *)self;
	ICDecompressEnd(mine->codec);
	LocalFree(mine->shown);
	mine->shown = NULL;
}

static void pictures_forget(converter *self) { ((pictures *)self)->lost = TRUE; }

/* The picture goes out with the times it came with. */
static HRESULT show(pictures *self, IMediaSample *sample)
{
	converter *const base = &self->base;
	const LONG size = pictures_room(base);
	REFERENCE_TIME start, stop;
	IMediaSample *next;
	BYTE *bytes;
	HRESULT status = take_output(base, &next);
	if (FAILED(status))
		return status;
	if (IMediaSample_GetSize(next) < size)
		status = VFW_E_BUFFER_OVERFLOW;
	else if (SUCCEEDED(status = IMediaSample_GetPointer(next, &bytes))) {
		const HRESULT timed = IMediaSample_GetTime(sample, &start, &stop);
		memcpy(bytes, self->shown, size);
		IMediaSample_SetActualDataLength(next, size);
		IMediaSample_SetTime(next, SUCCEEDED(timed) ? &start : NULL, timed == S_OK ? &stop : NULL);
		IMediaSample_SetSyncPoint(next, TRUE);
		IMediaSample_SetDiscontinuity(next, IMediaSample_IsDiscontinuity(sample) == S_OK);
		status = deliver(output_of(base), next);
	}
	IMediaSample_Release(next);
	return status;
}

static HRESULT pictures_convert(converter *self, IMediaSample *sample)
{
	pictures *const mine = (pictures *)self;
	const LONG size = IMediaSample_GetActualDataLength(sample);
	const BOOL whole = IMediaSample_IsSyncPoint(sample) == S_OK, ahead = IMediaSample_IsPreroll(sample) == S_OK;
	BITMAPINFOHEADER *const from = header_of(&input_of(self)->type);
	BYTE *bytes;
	HRESULT status;
	if (whole)
		mine->lost = FALSE;
	else if (IMediaSample_IsDiscontinuity(sample) == S_OK)
		mine->lost = TRUE;
	if (mine->lost || !size)
		return S_OK;
	if (FAILED(status = IMediaSample_GetPointer(sample, &bytes)))
		return status;
	from->biSizeImage = size;
	const DWORD answer = ICDecompress(mine->codec, (whole ? 0 : ICDECOMPRESS_NOTKEYFRAME) | (ahead ? ICDECOMPRESS_PREROLL : 0), from, bytes,
		header_of(&output_of(self)->type), mine->shown);
	return answer || ahead ? S_OK : show(mine, sample);
}

static const conversion pictures_how = {.input_name = L"XForm In", .output_name = L"XForm Out", .takes = pictures_takes, .gives = pictures_gives, .offer = pictures_offer,
	.joined = pictures_joined, .left = pictures_left, .room = pictures_room, .begin = pictures_begin, .end = pictures_end, .convert = pictures_convert, .forget = pictures_forget,
	.keeps = TRUE};

HRESULT make_pictures(IUnknown *outer, REFIID iid, void **out)
{
	return hand_over((filter *)make_converter(sizeof(pictures), &CLSID_AVIDec, outer, &pictures_how), iid, out);
}
