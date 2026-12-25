/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Types of streams: how they are stored, what they can be decoded into, and the objects that carry a type. */
#include "wmvcore.h"

static const struct {
	DWORD format;
	const GUID *subtype;
	WORD bits;
	DWORD code;
} pictures[] = {
	{RAVEN_MEDIA_NV12, &MEDIASUBTYPE_NV12, 12, MAKEFOURCC('N', 'V', '1', '2')}, {RAVEN_MEDIA_YV12, &MEDIASUBTYPE_YV12, 12, MAKEFOURCC('Y', 'V', '1', '2')},
	{RAVEN_MEDIA_I420, &MEDIASUBTYPE_IYUV, 12, MAKEFOURCC('I', 'Y', 'U', 'V')}, {RAVEN_MEDIA_YUY2, &MEDIASUBTYPE_YUY2, 16, MAKEFOURCC('Y', 'U', 'Y', '2')},
	{RAVEN_MEDIA_UYVY, &MEDIASUBTYPE_UYVY, 16, MAKEFOURCC('U', 'Y', 'V', 'Y')}, {RAVEN_MEDIA_BGRX, &MEDIASUBTYPE_RGB32, 32, BI_RGB},
	{RAVEN_MEDIA_BGR, &MEDIASUBTYPE_RGB24, 24, BI_RGB}, {RAVEN_MEDIA_BGR16, &MEDIASUBTYPE_RGB565, 16, BI_BITFIELDS}
};
enum { FIRST_PICTURE = 6 };

/* The first member of every type whose identifier only differs there: a format tag or the four letters of a codec. */
static GUID numbered(DWORD value)
{
	GUID made = MEDIASUBTYPE_PCM;
	made.Data1 = value;
	return made;
}

void clear_type(WM_MEDIA_TYPE *type) { LocalFree(type); }

/* A type and its format in one piece. */
static WM_MEDIA_TYPE *make_type(DWORD size)
{
	WM_MEDIA_TYPE *const made = LocalAlloc(LPTR, sizeof *made + size);
	if (made) {
		made->cbFormat = size;
		made->pbFormat = (BYTE *)(made + 1);
	}
	return made;
}

WM_MEDIA_TYPE *copy_type(const WM_MEDIA_TYPE *from)
{
	const DWORD size = from->pbFormat ? from->cbFormat : 0;
	WM_MEDIA_TYPE *const made = make_type(size);
	if (made) {
		BYTE *const format = made->pbFormat;
		*made = *from;
		made->pUnk = NULL;
		made->cbFormat = size;
		made->pbFormat = format;
		if (size)
			memcpy(format, from->pbFormat, size);
	}
	return made;
}

HRESULT give_type(const WM_MEDIA_TYPE *type, WM_MEDIA_TYPE *to, DWORD *size)
{
	const DWORD needed = sizeof *type + type->cbFormat, room = size ? *size : 0;
	if (!size)
		return E_POINTER;
	*size = needed;
	if (!to)
		return S_OK;
	if (room < needed)
		return ASF_BUFFER_TOO_SMALL;
	*to = *type;
	to->pbFormat = type->cbFormat ? (BYTE *)(to + 1) : NULL;
	memcpy(to + 1, type->pbFormat, type->cbFormat);
	return S_OK;
}

/* ---- how streams are stored ---- */

static DWORD video_code(DWORD format)
{
	switch (format) {
	case RAVEN_MEDIA_WMV1: return MAKEFOURCC('W', 'M', 'V', '1');
	case RAVEN_MEDIA_WMV2: return MAKEFOURCC('W', 'M', 'V', '2');
	case RAVEN_MEDIA_WMV3: return MAKEFOURCC('W', 'M', 'V', '3');
	case RAVEN_MEDIA_VC1: return MAKEFOURCC('W', 'V', 'C', '1');
	case RAVEN_MEDIA_MPEG4: return MAKEFOURCC('M', 'P', '4', 'S');
	case RAVEN_MEDIA_MJPEG: return MAKEFOURCC('M', 'J', 'P', 'G');
	case RAVEN_MEDIA_H264: return MAKEFOURCC('H', '2', '6', '4');
	}
	return 0;
}
