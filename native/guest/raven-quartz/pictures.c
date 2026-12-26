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
