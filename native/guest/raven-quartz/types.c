/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: media types. */
#include "quartz.h"

HRESULT copy_type(AM_MEDIA_TYPE *to, const AM_MEDIA_TYPE *from)
{
	*to = *from;
	to->pbFormat = NULL;
	if (from->cbFormat && from->pbFormat) {
		if (!(to->pbFormat = CoTaskMemAlloc(from->cbFormat))) {
			to->cbFormat = 0;
			to->pUnk = NULL;
			return E_OUTOFMEMORY;
		}
		memcpy(to->pbFormat, from->pbFormat, from->cbFormat);
	} else
		to->cbFormat = 0;
	if (to->pUnk)
		IUnknown_AddRef(to->pUnk);
	return S_OK;
}

void clear_type(AM_MEDIA_TYPE *type)
{
	CoTaskMemFree(type->pbFormat);
	if (type->pUnk)
		IUnknown_Release(type->pUnk);
	memset(type, 0, sizeof *type);
}

AM_MEDIA_TYPE *clone_type(const AM_MEDIA_TYPE *from)
{
	AM_MEDIA_TYPE *const made = CoTaskMemAlloc(sizeof *made);
	if (made && FAILED(copy_type(made, from))) {
		CoTaskMemFree(made);
		return NULL;
	}
	return made;
}

void delete_type(AM_MEDIA_TYPE *type)
{
	if (!type)
		return;
	clear_type(type);
	CoTaskMemFree(type);
}

BOOL same_type(const AM_MEDIA_TYPE *left, const AM_MEDIA_TYPE *right)
{
	return same(&left->majortype, &right->majortype) && same(&left->subtype, &right->subtype) && same(&left->formattype, &right->formattype) &&
		left->cbFormat == right->cbFormat && (!left->cbFormat || !memcmp(left->pbFormat, right->pbFormat, left->cbFormat));
}

BOOL fits_type(const AM_MEDIA_TYPE *type, const AM_MEDIA_TYPE *wanted)
{
	if (!wanted)
		return TRUE;
	if (!same(&wanted->majortype, &GUID_NULL) && !same(&wanted->majortype, &type->majortype))
		return FALSE;
	if (!same(&wanted->subtype, &GUID_NULL) && !same(&wanted->subtype, &type->subtype))
		return FALSE;
	if (same(&wanted->formattype, &GUID_NULL))
		return TRUE;
	return same(&wanted->formattype, &type->formattype) &&
		(!wanted->cbFormat || (wanted->cbFormat == type->cbFormat && !memcmp(wanted->pbFormat, type->pbFormat, type->cbFormat)));
}

const BITMAPINFOHEADER *picture_of(const AM_MEDIA_TYPE *type)
{
	if (same(&type->formattype, &FORMAT_VideoInfo) && type->cbFormat >= sizeof(VIDEOINFOHEADER))
		return &((const VIDEOINFOHEADER *)type->pbFormat)->bmiHeader;
	if (same(&type->formattype, &FORMAT_VideoInfo2) && type->cbFormat >= sizeof(VIDEOINFOHEADER2))
		return &((const VIDEOINFOHEADER2 *)type->pbFormat)->bmiHeader;
	return NULL;
}
