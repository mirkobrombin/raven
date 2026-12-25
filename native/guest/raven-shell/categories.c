/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the component categories manager (CLSID_StdComponentCategoriesMgr), which says what kinds of things a class can
 * do. The categories are keys of the registry, each with a description for every language; a class lists those it implements and those
 * it needs. */
#include "object.h"

#include <comcat.h>

#define KEY_ROOM 128
#define GUID_ROOM 39
#define IMPLEMENTED L"Implemented Categories"
#define REQUIRED L"Required Categories"

typedef struct {
	Object object;
	Face registrar, information;
} Manager;

/* Identifiers or categories, all read at once. */
typedef struct {
	Object object;
	Face face;
	SIZE_T size;
	ULONG count, room, at;
	BYTE *items;
} List;

/* ---- lists ---- */

static HRESULT append(List *self, const void *item)
{
	if (self->count == self->room) {
		const ULONG room = self->room ? self->room * 2 : 16;
		BYTE *const grown = self->items ? HeapReAlloc(GetProcessHeap(), 0, self->items, room * self->size)
			: HeapAlloc(GetProcessHeap(), 0, room * self->size);
		if (!grown)
			return E_OUTOFMEMORY;
		self->items = grown;
		self->room = room;
	}
	memcpy(self->items + self->count++ * self->size, item, self->size);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE list_next(void *face, ULONG wanted, void *out, ULONG *fetched)
{
	List *const self = OBJECT_OF(List, face);
	const ULONG given = min(wanted, self->count - self->at);
	if (!out)
		return E_POINTER;
	memcpy(out, self->items + self->at * self->size, given * self->size);
	self->at += given;
	if (fetched)
		*fetched = given;
	return given == wanted ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE list_skip(void *face, ULONG count)
{
	List *const self = OBJECT_OF(List, face);
	const ULONG passed = min(count, self->count - self->at);
	self->at += passed;
	return passed == count ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE list_reset(void *face)
{
	OBJECT_OF(List, face)->at = 0;
	return S_OK;
}

static void list_end(Object *object)
{
	HeapFree(GetProcessHeap(), 0, ((List *)object)->items);
}

static List *make_list(const FaceEntry *faces, SIZE_T size)
{
	List *const self = raven_new_object(sizeof *self, faces, list_end);
	if (self)
		self->size = size;
	return self;
}

static HRESULT STDMETHODCALLTYPE list_clone(void *face, void **out)
{
	const List *const self = OBJECT_OF(List, face);
	List *copy;
	HRESULT status = S_OK;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(copy = make_list(self->object.faces, self->size)))
		return E_OUTOFMEMORY;
	for (ULONG at = 0; at < self->count && SUCCEEDED(status); ++at)
		status = append(copy, self->items + at * self->size);
	copy->at = self->at;
	if (SUCCEEDED(status))
		return raven_hand_out(copy, self->object.faces->iid, out);
	raven_face_release(&copy->face);
	return status;
}

static const IEnumGUIDVtbl guid_methods = {UNKNOWN_METHODS, (void *)list_next, (void *)list_skip, (void *)list_reset, (void *)list_clone};
static const IEnumCATEGORYINFOVtbl category_methods = {UNKNOWN_METHODS, (void *)list_next, (void *)list_skip, (void *)list_reset, (void *)list_clone};
static const FaceEntry guid_faces[] = {FACE(List, face, IID_IEnumGUID, guid_methods), NO_FACE};
static const FaceEntry category_faces[] = {FACE(List, face, IID_IEnumCATEGORYINFO, category_methods), NO_FACE};

/* ---- the registry ---- */

static HRESULT category_key(REFCATID category, WCHAR *out)
{
	WCHAR text[GUID_ROOM];
	if (!StringFromGUID2(category, text, GUID_ROOM))
		return E_INVALIDARG;
	lstrcpyW(out, L"Component Categories\\");
	lstrcatW(out, text);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE registrar_add(ICatRegister *face, ULONG count, CATEGORYINFO categories[])
{
	if (count && !categories)
		return E_POINTER;
	for (ULONG at = 0; at < count; ++at) {
		WCHAR key[KEY_ROOM], locale[12];
		HRESULT status = category_key(&categories[at].catid, key);
		if (FAILED(status))
			return status;
		wnsprintfW(locale, ARRAYSIZE(locale), L"%lX", categories[at].lcid);
		if (RegSetKeyValueW(HKEY_CLASSES_ROOT, key, locale, REG_SZ, categories[at].szDescription,
				((DWORD)lstrlenW(categories[at].szDescription) + 1) * sizeof(WCHAR)))
			return CAT_E_CATIDNOEXIST;
	}
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE registrar_remove(ICatRegister *face, ULONG count, CATID categories[])
{
	if (count && !categories)
		return E_POINTER;
	for (ULONG at = 0; at < count; ++at) {
		WCHAR key[KEY_ROOM];
		if (SUCCEEDED(category_key(&categories[at], key)))
			RegDeleteTreeW(HKEY_CLASSES_ROOT, key);
	}
	return S_OK;
}

/* "CLSID\{class}\Implemented Categories", with a category of it when there is one. */
static void class_key(REFCLSID class, const WCHAR *list, REFCATID category, WCHAR *out)
{
	WCHAR text[GUID_ROOM];
	StringFromGUID2(class, text, GUID_ROOM);
	lstrcpyW(out, L"CLSID\\");
	lstrcatW(out, text);
	lstrcatW(out, L"\\");
	lstrcatW(out, list);
	if (category) {
		StringFromGUID2(category, text, GUID_ROOM);
		lstrcatW(out, L"\\");
		lstrcatW(out, text);
	}
}

static HRESULT list_categories(REFCLSID class, const WCHAR *list, ULONG count, const CATID *categories, BOOL add)
{
	if (count && !categories)
		return E_POINTER;
	for (ULONG at = 0; at < count; ++at) {
		WCHAR path[KEY_ROOM * 2];
		HKEY key;
		LSTATUS failure;
		class_key(class, list, &categories[at], path);
		if (!add) {
			RegDeleteKeyW(HKEY_CLASSES_ROOT, path);
			continue;
		}
		if ((failure = RegCreateKeyExW(HKEY_CLASSES_ROOT, path, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL)))
			return HRESULT_FROM_WIN32(failure);
		RegCloseKey(key);
	}
	/* The list goes with the last of its categories. */
	if (!add) {
		WCHAR path[KEY_ROOM * 2];
		class_key(class, list, NULL, path);
		RegDeleteKeyW(HKEY_CLASSES_ROOT, path);
	}
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE registrar_implements(ICatRegister *face, REFCLSID class, ULONG count, CATID categories[])
{
	return list_categories(class, IMPLEMENTED, count, categories, TRUE);
}

static HRESULT STDMETHODCALLTYPE registrar_implements_not(ICatRegister *face, REFCLSID class, ULONG count, CATID categories[])
{
	return list_categories(class, IMPLEMENTED, count, categories, FALSE);
}

static HRESULT STDMETHODCALLTYPE registrar_needs(ICatRegister *face, REFCLSID class, ULONG count, CATID categories[])
{
	return list_categories(class, REQUIRED, count, categories, TRUE);
}

static HRESULT STDMETHODCALLTYPE registrar_needs_not(ICatRegister *face, REFCLSID class, ULONG count, CATID categories[])
{
	return list_categories(class, REQUIRED, count, categories, FALSE);
}

/* ---- questions ---- */

/* The description in the language asked for, in its main one, in the user's or in English, whichever comes first, or else in any. */
static HRESULT describe(const WCHAR *category, LCID locale, WCHAR *out, DWORD characters)
{
	const LCID tried[] = {locale, PRIMARYLANGID(locale), GetUserDefaultLCID(), 0x409, 9};
	WCHAR key[KEY_ROOM] = L"Component Categories\\", name[16];
	HKEY opened;
	LSTATUS failure = ERROR_FILE_NOT_FOUND;
	lstrcatW(key, category);
	if (RegOpenKeyExW(HKEY_CLASSES_ROOT, key, 0, KEY_READ, &opened))
		return CAT_E_CATIDNOEXIST;
	*out = 0;
	for (UINT at = 0; at < ARRAYSIZE(tried) && failure; ++at) {
		DWORD size = characters * sizeof(WCHAR);
		wnsprintfW(name, ARRAYSIZE(name), L"%lX", tried[at]);
		failure = RegGetValueW(opened, NULL, name, RRF_RT_REG_SZ, NULL, out, &size);
	}
	if (failure) {
		DWORD length = ARRAYSIZE(name), size = characters * sizeof(WCHAR);
		if (!RegEnumValueW(opened, 0, name, &length, NULL, NULL, NULL, NULL))
			failure = RegGetValueW(opened, NULL, name, RRF_RT_REG_SZ, NULL, out, &size);
	}
	RegCloseKey(opened);
	return failure ? CAT_E_NODESCRIPTION : S_OK;
}
