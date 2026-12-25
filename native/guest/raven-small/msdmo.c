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

EXPORT HRESULT WINAPI DMOGetName(REFCLSID object, WCHAR name[80])
{
	WCHAR text[GUID_TEXT];
	DWORD size = 80 * sizeof(WCHAR);
	HKEY key;
	LSTATUS status;
	if (!object || !name)
		return E_POINTER;
	text_of(object, text);
	if (open_object(text, &key))
		return E_FAIL;
	status = RegGetValueW(key, NULL, NULL, RRF_RT_REG_SZ, NULL, name, &size);
	RegCloseKey(key);
	if (status && status != ERROR_MORE_DATA)
		*name = 0;
	return status == ERROR_FILE_NOT_FOUND ? S_FALSE : status && status != ERROR_MORE_DATA ? E_FAIL : S_OK;
}

/* The types a value of the object lists; the caller frees them. */
static DMO_PARTIAL_MEDIATYPE *types_of(HKEY key, const WCHAR *value, DWORD *count)
{
	DWORD size = 0;
	DMO_PARTIAL_MEDIATYPE *types;
	*count = 0;
	if (RegGetValueW(key, NULL, value, RRF_RT_REG_BINARY, NULL, NULL, &size) || !size || !(types = CoTaskMemAlloc(size)))
		return NULL;
	if (RegGetValueW(key, NULL, value, RRF_RT_REG_BINARY, NULL, types, &size)) {
		CoTaskMemFree(types);
		return NULL;
	}
	*count = size / sizeof *types;
	return types;
}

static BOOL hand_types(HKEY key, const WCHAR *value, ULONG room, ULONG *given, DMO_PARTIAL_MEDIATYPE *out)
{
	DWORD count;
	DMO_PARTIAL_MEDIATYPE *const types = types_of(key, value, &count);
	*given = min(count, room);
	if (*given && out)
		CopyMemory(out, types, *given * sizeof *types);
	CoTaskMemFree(types);
	return count <= room;
}

EXPORT HRESULT WINAPI DMOGetTypes(REFCLSID object, ULONG inputs, ULONG *input_count, DMO_PARTIAL_MEDIATYPE *input, ULONG outputs, ULONG *output_count,
	DMO_PARTIAL_MEDIATYPE *output)
{
	WCHAR text[GUID_TEXT];
	HKEY key;
	BOOL whole;
	if (!object || !input_count || !output_count || (inputs && !input) || (outputs && !output))
		return E_POINTER;
	text_of(object, text);
	if (open_object(text, &key))
		return E_FAIL;
	whole = hand_types(key, L"InputTypes", inputs, input_count, input);
	whole &= hand_types(key, L"OutputTypes", outputs, output_count, output);
	RegCloseKey(key);
	return whole ? S_OK : S_FALSE;
}

/* ---- The objects one after the other ---- */

typedef struct {
	IEnumDMO face;
	LONG references;
	ULONG count, next;
	CLSID items[];
} object_list;

static HRESULT make_list(ULONG count, object_list **out);

static HRESULT WINAPI list_query(IEnumDMO *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IEnumDMO))
		return E_NOINTERFACE;
	*out = face;
	IEnumDMO_AddRef(face);
	return S_OK;
}

static ULONG WINAPI list_reference(IEnumDMO *face) { return InterlockedIncrement(&((object_list *)face)->references); }

static ULONG WINAPI list_release(IEnumDMO *face)
{
	const LONG left = InterlockedDecrement(&((object_list *)face)->references);
	if (!left)
		CoTaskMemFree(face);
	return left;
}

static HRESULT WINAPI list_next(IEnumDMO *face, DWORD count, CLSID *objects, WCHAR **names, DWORD *fetched)
{
	object_list *const self = (object_list *)face;
	DWORD done = 0;
	if (!objects || (count > 1 && !fetched))
		return E_POINTER;
	for (; done < count && self->next < self->count; ++done) {
		objects[done] = self->items[self->next++];
		if (names) {
			WCHAR name[80] = L"";
			DMOGetName(&objects[done], name);
			if ((names[done] = CoTaskMemAlloc((lstrlenW(name) + 1) * sizeof(WCHAR))))
				lstrcpyW(names[done], name);
		}
	}
	if (fetched)
		*fetched = done;
	return done == count ? S_OK : S_FALSE;
}

static HRESULT WINAPI list_skip(IEnumDMO *face, DWORD count)
{
	object_list *const self = (object_list *)face;
	const ULONG left = self->count - self->next;
	self->next += min(count, left);
	return count <= left ? S_OK : S_FALSE;
}

static HRESULT WINAPI list_reset(IEnumDMO *face)
{
	((object_list *)face)->next = 0;
	return S_OK;
}

static HRESULT WINAPI list_clone(IEnumDMO *face, IEnumDMO **out)
{
	object_list *const self = (object_list *)face, *copy;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (FAILED(status = make_list(self->count, &copy)))
		return status;
	CopyMemory(copy->items, self->items, self->count * sizeof *self->items);
	copy->next = self->next;
	*out = &copy->face;
	return S_OK;
}

static IEnumDMOVtbl list_table = {list_query, list_reference, list_release, list_next, list_skip, list_reset, list_clone};

static HRESULT make_list(ULONG count, object_list **out)
{
	object_list *const self = CoTaskMemAlloc(sizeof *self + count * sizeof *self->items);
	if (!self)
		return E_OUTOFMEMORY;
	self->face.lpVtbl = &list_table;
	self->references = 1;
	self->count = count;
	self->next = 0;
	*out = self;
	return S_OK;
}

static BOOL alike(const GUID *one, const GUID *other) { return IsEqualGUID(one, other) || IsEqualGUID(one, &GUID_NULL) || IsEqualGUID(other, &GUID_NULL); }

/* Whether the object lists one of the types asked for; a null identifier stands for any. */
static BOOL takes(HKEY key, const WCHAR *value, DWORD count, const DMO_PARTIAL_MEDIATYPE *wanted)
{
	DWORD have;
	BOOL found = !count;
	DMO_PARTIAL_MEDIATYPE *const types = found ? NULL : types_of(key, value, &have);
	for (DWORD index = 0; types && !found && index < count; ++index)
		for (DWORD each = 0; !found && each < have; ++each)
			found = alike(&types[each].type, &wanted[index].type) && alike(&types[each].subtype, &wanted[index].subtype);
	CoTaskMemFree(types);
	return found;
}

EXPORT HRESULT WINAPI DMOEnum(REFGUID category, DWORD flags, DWORD inputs, const DMO_PARTIAL_MEDIATYPE *input, DWORD outputs,
	const DMO_PARTIAL_MEDIATYPE *output, IEnumDMO **out)
{
	WCHAR path[128] = OBJECTS, text[64];
	DWORD room = 0;
	object_list *list;
	HRESULT status;
	HKEY keys = NULL;
	if (!category || !out || (inputs && !input) || (outputs && !output))
		return E_POINTER;
	*out = NULL;
	if (!IsEqualGUID(category, &GUID_NULL)) {
		lstrcpyW(path, CATEGORIES L"\\");
		text_of(category, text);
		lstrcatW(path, text);
	}
	if (!RegOpenKeyExW(HKEY_CLASSES_ROOT, path, 0, KEY_READ, &keys))
		RegQueryInfoKeyW(keys, NULL, NULL, NULL, &room, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
	if (FAILED(status = make_list(room, &list))) {
		RegCloseKey(keys);
		return status;
	}
	list->count = 0;
	for (DWORD index = 0, size = ARRAYSIZE(text); keys && list->count < room && !RegEnumKeyExW(keys, index, text, &size, NULL, NULL, NULL, NULL);
		++index, size = ARRAYSIZE(text)) {
		HKEY key;
		if (!guid_of(text, &list->items[list->count]) || open_object(text, &key))
			continue;
		if (((flags & DMO_ENUMF_INCLUDE_KEYED) || RegQueryValueExW(key, L"Keyed", NULL, NULL, NULL, NULL)) &&
			takes(key, L"InputTypes", inputs, input) && takes(key, L"OutputTypes", outputs, output))
			++list->count;
		RegCloseKey(key);
	}
	if (keys)
		RegCloseKey(keys);
	*out = &list->face;
	return S_OK;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) { return TRUE; }
