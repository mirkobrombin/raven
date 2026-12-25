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

EXPORT HRESULT WINAPI MoDeleteMediaType(DMO_MEDIA_TYPE *type)
{
	if (!type)
		return E_POINTER;
	MoFreeMediaType(type);
	CoTaskMemFree(type);
	return S_OK;
}

EXPORT HRESULT WINAPI MoDuplicateMediaType(DMO_MEDIA_TYPE **out, const DMO_MEDIA_TYPE *from)
{
	HRESULT status;
	if (!out || !from)
		return E_POINTER;
	if (!(*out = CoTaskMemAlloc(sizeof **out)))
		return E_OUTOFMEMORY;
	if (FAILED(status = MoCopyMediaType(*out, from))) {
		CoTaskMemFree(*out);
		*out = NULL;
	}
	return status;
}

static LSTATUS put_types(HKEY key, const WCHAR *name, const DMO_PARTIAL_MEDIATYPE *types, DWORD count)
{
	return count && types ? RegSetValueExW(key, name, 0, REG_BINARY, (const BYTE *)types, count * sizeof *types) : ERROR_SUCCESS;
}

EXPORT HRESULT WINAPI DMORegister(LPCWSTR name, REFCLSID object, REFGUID category, DWORD flags, DWORD inputs, const DMO_PARTIAL_MEDIATYPE *input,
	DWORD outputs, const DMO_PARTIAL_MEDIATYPE *output)
{
	WCHAR path[192] = OBJECTS L"\\", text[GUID_TEXT];
	HKEY key;
	LSTATUS status;
	if (!name || !object || !category || IsEqualGUID(category, &GUID_NULL))
		return E_INVALIDARG;
	text_of(object, text);
	lstrcatW(path, text);
	if ((status = RegCreateKeyExW(HKEY_CLASSES_ROOT, path, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL)))
		return HRESULT_FROM_WIN32(status);
	status = RegSetValueExW(key, NULL, 0, REG_SZ, (const BYTE *)name, (lstrlenW(name) + 1) * sizeof(WCHAR));
	if (!status && (flags & DMO_REGISTERF_IS_KEYED))
		status = RegSetValueExW(key, L"Keyed", 0, REG_SZ, (const BYTE *)L"", sizeof(WCHAR));
	if (!status)
		status = put_types(key, L"InputTypes", input, inputs);
	if (!status)
		status = put_types(key, L"OutputTypes", output, outputs);
	RegCloseKey(key);
	if (status)
		return HRESULT_FROM_WIN32(status);
	lstrcpyW(path, CATEGORIES L"\\");
	{
		WCHAR group[GUID_TEXT];
		text_of(category, group);
		lstrcatW(path, group);
	}
	lstrcatW(path, L"\\");
	lstrcatW(path, text);
	if (!(status = RegCreateKeyExW(HKEY_CLASSES_ROOT, path, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL)))
		RegCloseKey(key);
	return HRESULT_FROM_WIN32(status);
}

EXPORT HRESULT WINAPI DMOUnregister(REFCLSID object, REFGUID category)
{
	WCHAR text[GUID_TEXT], path[192], group[GUID_TEXT];
	BOOL listed = FALSE, removed = FALSE;
	HKEY groups;
	if (!object || !category)
		return E_POINTER;
	text_of(object, text);
	if (RegOpenKeyExW(HKEY_CLASSES_ROOT, CATEGORIES, 0, KEY_READ, &groups))
		return S_FALSE;
	/* Out of the category, or out of all; the object itself goes when no category has it any more. */
	for (DWORD index = 0, size = GUID_TEXT; !RegEnumKeyExW(groups, index, group, &size, NULL, NULL, NULL, NULL); ++index, size = GUID_TEXT) {
		GUID id;
		HKEY member;
		if (!guid_of(group, &id))
			continue;
		lstrcpyW(path, group);
		lstrcatW(path, L"\\");
		lstrcatW(path, text);
		if (IsEqualGUID(category, &GUID_NULL) || IsEqualGUID(category, &id))
			removed |= !RegDeleteKeyW(groups, path);
		else if (!RegOpenKeyExW(groups, path, 0, KEY_READ, &member)) {
			listed = TRUE;
			RegCloseKey(member);
		}
	}
	RegCloseKey(groups);
	if (!listed) {
		lstrcpyW(path, OBJECTS L"\\");
		lstrcatW(path, text);
		removed |= !RegDeleteKeyW(HKEY_CLASSES_ROOT, path);
	}
	return removed ? S_OK : S_FALSE;
}
