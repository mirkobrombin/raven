/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the picture in a sample of video, as its type describes it. */
#include "frame.h"

static const struct {
	const GUID *subtype;
	DWORD format;
} known[] = {
	{&MEDIASUBTYPE_RGB32, D3DFMT_X8R8G8B8}, {&MEDIASUBTYPE_ARGB32, D3DFMT_A8R8G8B8}, {&MEDIASUBTYPE_RGB24, D3DFMT_R8G8B8},
	{&MEDIASUBTYPE_RGB565, D3DFMT_R5G6B5}, {&MEDIASUBTYPE_RGB555, D3DFMT_X1R5G5B5}, {&MEDIASUBTYPE_NV12, MAKEFOURCC('N', 'V', '1', '2')},
	{&MEDIASUBTYPE_YV12, MAKEFOURCC('Y', 'V', '1', '2')}, {&MEDIASUBTYPE_IYUV, MAKEFOURCC('I', '4', '2', '0')},
	{&MEDIASUBTYPE_YUY2, MAKEFOURCC('Y', 'U', 'Y', '2')}, {&MEDIASUBTYPE_UYVY, MAKEFOURCC('U', 'Y', 'V', 'Y')}
};

static DWORD format_of(const AM_MEDIA_TYPE *type)
{
	SIZE_T index;
	for (index = 0; index < ARRAYSIZE(known); ++index)
		if (same(known[index].subtype, &type->subtype))
			return known[index].format;
	return 0;
}

const GUID *shown_subtype(ULONG index) { return index < ARRAYSIZE(known) ? known[index].subtype : NULL; }

BOOL shows(const AM_MEDIA_TYPE *type)
{
	const BITMAPINFOHEADER *const header = picture_of(type);
	return same(&type->majortype, &MEDIATYPE_Video) && header && header->biWidth > 0 && header->biHeight && format_of(type);
}

/* The part of the picture that the type calls visible. */
RECT visible(const AM_MEDIA_TYPE *type, const BITMAPINFOHEADER *header)
{
	const RECT *const named = &((const VIDEOINFOHEADER *)type->pbFormat)->rcSource;
	const RECT whole = {0, 0, header->biWidth, magnitude(header->biHeight)};
	RECT part;
	return IntersectRect(&part, named, &whole) && !part.left && !part.top ? part : whole;
}

HRESULT frame_of(const AM_MEDIA_TYPE *type, const BYTE *bytes, LONG size, picture *out, RECT *shown)
{
	const BITMAPINFOHEADER *const header = picture_of(type);
	const LONG lines = magnitude(header->biHeight);
	const DWORD format = format_of(type);
	const BOOL colours = format == D3DFMT_X8R8G8B8 || format == D3DFMT_A8R8G8B8 || format == D3DFMT_R8G8B8 || format == D3DFMT_R5G6B5 || format == D3DFMT_X1R5G5B5;
	const BOOL packed = format == MAKEFOURCC('Y', 'U', 'Y', '2') || format == MAKEFOURCC('U', 'Y', 'V', 'Y');
	const LONG stride = colours || packed ? (header->biWidth * header->biBitCount + 31) / 32 * 4 : (header->biWidth + 3) & ~3;
	*shown = visible(type, header);
	if (picture_size(format, lines, stride) > (SIZE_T)size)
		return VFW_E_BUFFER_OVERFLOW;
	*out = (picture){.format = format, .bytes = bytes, .width = shown->right, .height = lines, .stride = stride, .high = lines >= 720};
	/* Colours start with the last line. */
	if (colours && header->biHeight > 0) {
		out->bytes += (SIZE_T)(lines - 1) * stride;
		out->stride = -stride;
	}
	return S_OK;
}
