/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* msdmo.dll: the media types of DirectX media objects, and the registry's list of the objects by category and by what they take and give. */
#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <initguid.h>
#include <dmo.h>

#define EXPORT __declspec(dllexport)
#define OBJECTS L"DirectShow\\MediaObjects"
#define CATEGORIES OBJECTS L"\\Categories"
/* A class identifier without its braces, as the names of these keys are written. */
#define GUID_TEXT 39

static void text_of(REFGUID id, WCHAR *text)
{
	WCHAR braced[GUID_TEXT];
	StringFromGUID2(id, braced, GUID_TEXT);
	braced[37] = 0;
	lstrcpyW(text, braced + 1);
}

static BOOL guid_of(const WCHAR *text, GUID *id)
{
	WCHAR braced[GUID_TEXT] = L"{";
	if (lstrlenW(text) != 36)
		return FALSE;
	lstrcatW(braced, text);
	lstrcatW(braced, L"}");
	return SUCCEEDED(CLSIDFromString(braced, id));
}

static LSTATUS open_object(const WCHAR *object, HKEY *key)
{
	WCHAR path[128] = OBJECTS L"\\";
	lstrcatW(path, object);
	return RegOpenKeyExW(HKEY_CLASSES_ROOT, path, 0, KEY_READ, key);
}

EXPORT HRESULT WINAPI MoInitMediaType(DMO_MEDIA_TYPE *type, DWORD format)
{
	if (!type)
		return E_POINTER;
	ZeroMemory(type, sizeof *type);
	if (format && !(type->pbFormat = CoTaskMemAlloc(format)))
		return E_OUTOFMEMORY;
	type->cbFormat = format;
	return S_OK;
}

EXPORT HRESULT WINAPI MoFreeMediaType(DMO_MEDIA_TYPE *type)
{
	if (!type)
		return E_POINTER;
	if (type->pUnk)
		IUnknown_Release(type->pUnk);
	CoTaskMemFree(type->pbFormat);
	type->pUnk = NULL;
	type->pbFormat = NULL;
	return S_OK;
}

EXPORT HRESULT WINAPI MoCopyMediaType(DMO_MEDIA_TYPE *to, const DMO_MEDIA_TYPE *from)
{
	BYTE *format = NULL;
	if (!to || !from)
		return E_POINTER;
	if (from->cbFormat && from->pbFormat) {
		if (!(format = CoTaskMemAlloc(from->cbFormat)))
			return E_OUTOFMEMORY;
		CopyMemory(format, from->pbFormat, from->cbFormat);
	}
	*to = *from;
	to->pbFormat = format;
	if (to->pUnk)
		IUnknown_AddRef(to->pUnk);
	return S_OK;
}

EXPORT HRESULT WINAPI MoCreateMediaType(DMO_MEDIA_TYPE **out, DWORD format)
{
	HRESULT status;
	if (!out)
		return E_POINTER;
	if (!(*out = CoTaskMemAlloc(sizeof **out)))
		return E_OUTOFMEMORY;
	if (FAILED(status = MoInitMediaType(*out, format))) {
		CoTaskMemFree(*out);
		*out = NULL;
	}
	return status;
}
