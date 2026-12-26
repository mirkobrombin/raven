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

static HRESULT STDMETHODCALLTYPE information_categories(ICatInformation *face, LCID locale, IEnumCATEGORYINFO **out)
{
	List *list;
	HKEY key;
	if (!out)
		return E_POINTER;
	if (!(list = make_list(category_faces, sizeof(CATEGORYINFO))))
		return E_OUTOFMEMORY;
	if (!RegOpenKeyExW(HKEY_CLASSES_ROOT, L"Component Categories", 0, KEY_READ, &key)) {
		WCHAR name[GUID_ROOM + 1];
		for (DWORD at = 0;; ++at) {
			CATEGORYINFO found = {.lcid = locale};
			DWORD length = ARRAYSIZE(name);
			const LSTATUS failure = RegEnumKeyExW(key, at, name, &length, NULL, NULL, NULL, NULL);
			if (failure == ERROR_MORE_DATA)
				continue;
			if (failure)
				break;
			if (FAILED(CLSIDFromString(name, &found.catid)))
				continue;
			describe(name, locale, found.szDescription, ARRAYSIZE(found.szDescription));
			append(list, &found);
		}
		RegCloseKey(key);
	}
	return raven_hand_out(list, &IID_IEnumCATEGORYINFO, (void **)out);
}

static HRESULT STDMETHODCALLTYPE information_describe(ICatInformation *face, REFCATID category, LCID locale, LPWSTR *out)
{
	WCHAR name[GUID_ROOM], text[128];
	HRESULT status;
	if (!category || !out)
		return E_INVALIDARG;
	*out = NULL;
	StringFromGUID2(category, name, GUID_ROOM);
	if (FAILED(status = describe(name, locale, text, ARRAYSIZE(text))))
		return status;
	return (*out = raven_text(text)) ? S_OK : E_OUTOFMEMORY;
}

static BOOL has_category(REFCLSID class, const WCHAR *list, REFCATID category)
{
	WCHAR path[KEY_ROOM * 2];
	HKEY key;
	class_key(class, list, category, path);
	if (RegOpenKeyExW(HKEY_CLASSES_ROOT, path, 0, KEY_READ, &key))
		return FALSE;
	RegCloseKey(key);
	return TRUE;
}

static HRESULT read_categories(REFCLSID class, const WCHAR *which, IEnumGUID **out)
{
	WCHAR path[KEY_ROOM * 2], name[GUID_ROOM + 1];
	List *const list = make_list(guid_faces, sizeof(GUID));
	HKEY key;
	if (!list)
		return E_OUTOFMEMORY;
	class_key(class, which, NULL, path);
	if (!RegOpenKeyExW(HKEY_CLASSES_ROOT, path, 0, KEY_READ, &key)) {
		DWORD length = ARRAYSIZE(name);
		GUID found;
		for (DWORD at = 0; !RegEnumKeyExW(key, at, name, &length, NULL, NULL, NULL, NULL); ++at, length = ARRAYSIZE(name))
			if (SUCCEEDED(CLSIDFromString(name, &found)))
				append(list, &found);
		RegCloseKey(key);
	}
	return raven_hand_out(list, &IID_IEnumGUID, (void **)out);
}

/* A class is one of those asked for when it implements any of the first, or no matter which when the count is -1, and needs nothing the
 * second leave out. */
static BOOL fits(REFCLSID class, ULONG count, const CATID *implemented, ULONG allowed, const CATID *required)
{
	IEnumGUID *needs;
	CATID need;
	BOOL found = count == ~0U;
	for (ULONG at = 0; at < count && !found; ++at)
		found = has_category(class, IMPLEMENTED, &implemented[at]);
	if (!found || allowed == ~0U || FAILED(read_categories(class, REQUIRED, &needs)))
		return found;
	while (found && IEnumGUID_Next(needs, 1, &need, NULL) == S_OK) {
		BOOL given = FALSE;
		for (ULONG at = 0; at < allowed && !given; ++at)
			given = IsEqualGUID(&need, &required[at]);
		found = given;
	}
	IEnumGUID_Release(needs);
	return found;
}

static HRESULT STDMETHODCALLTYPE information_classes(ICatInformation *face, ULONG count, const CATID implemented[], ULONG allowed,
	const CATID required[], IEnumGUID **out)
{
	WCHAR name[GUID_ROOM + 1];
	List *list;
	HKEY key;
	if (!out || !count || (count != ~0U && !implemented) || (allowed && allowed != ~0U && !required))
		return E_INVALIDARG;
	*out = NULL;
	if (!(list = make_list(guid_faces, sizeof(GUID))))
		return E_OUTOFMEMORY;
	if (!RegOpenKeyExW(HKEY_CLASSES_ROOT, L"CLSID", 0, KEY_READ, &key)) {
		for (DWORD at = 0;; ++at) {
			DWORD length = ARRAYSIZE(name);
			const LSTATUS failure = RegEnumKeyExW(key, at, name, &length, NULL, NULL, NULL, NULL);
			CLSID class;
			if (failure && failure != ERROR_MORE_DATA)
				break;
			if (!failure && SUCCEEDED(CLSIDFromString(name, &class)) && fits(&class, count, implemented, allowed, required))
				append(list, &class);
		}
		RegCloseKey(key);
	}
	return raven_hand_out(list, &IID_IEnumGUID, (void **)out);
}

static HRESULT STDMETHODCALLTYPE information_is(ICatInformation *face, REFCLSID class, ULONG count, const CATID implemented[], ULONG allowed,
	const CATID required[])
{
	if ((count && count != ~0U && !implemented) || (allowed && allowed != ~0U && !required))
		return E_POINTER;
	return fits(class, count, implemented, allowed, required) ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE information_implemented(ICatInformation *face, REFCLSID class, IEnumGUID **out)
{
	return class && out ? read_categories(class, IMPLEMENTED, out) : E_POINTER;
}

static HRESULT STDMETHODCALLTYPE information_required(ICatInformation *face, REFCLSID class, IEnumGUID **out)
{
	return class && out ? read_categories(class, REQUIRED, out) : E_POINTER;
}

static const ICatRegisterVtbl registrar_methods = {UNKNOWN_METHODS, registrar_add, registrar_remove, registrar_implements, registrar_implements_not,
	registrar_needs, registrar_needs_not};
static const ICatInformationVtbl information_methods = {UNKNOWN_METHODS, information_categories, information_describe, information_classes,
	information_is, information_implemented, information_required};
static const FaceEntry manager_faces[] = {FACE(Manager, registrar, IID_ICatRegister, registrar_methods),
	FACE(Manager, information, IID_ICatInformation, information_methods), NO_FACE};

HRESULT raven_make_category_manager(REFIID iid, void **out)
{
	return raven_hand_out(raven_new_object(sizeof(Manager), manager_faces, NULL), iid, out);
}
