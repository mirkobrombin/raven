/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven browser control component: Internet shortcuts, the files with the extension url that hold an address of the web and an icon.
 *
 * What a shortcut holds lives in its property set, which programs may read and change as well; loading fills it from the file and saving
 * writes it back, leaving alone what else the file has. */
#include "browser.h"
#include <intshcut.h>
#include <isguids.h>
#include <shlobj.h>
#include <shlguid.h>
#include <shlwapi.h>
#include <shellapi.h>

static const WCHAR section[] = L"InternetShortcut";

typedef struct {
	IUniformResourceLocatorW IUniformResourceLocatorW_iface;
	IUniformResourceLocatorA IUniformResourceLocatorA_iface;
	IPersistFile IPersistFile_iface;
	IPropertySetStorage *sets;
	LONG references;
	BOOL changed;
	WCHAR *file;
} shortcut;

static shortcut *from_wide(IUniformResourceLocatorW *iface) { return CONTAINING_RECORD(iface, shortcut, IUniformResourceLocatorW_iface); }
static shortcut *from_narrow(IUniformResourceLocatorA *iface) { return CONTAINING_RECORD(iface, shortcut, IUniformResourceLocatorA_iface); }
static shortcut *from_file(IPersistFile *iface) { return CONTAINING_RECORD(iface, shortcut, IPersistFile_iface); }

/* ---- the properties ---- */

static HRESULT property_get(shortcut *self, PROPID id, PROPVARIANT *value)
{
	const PROPSPEC which = {.ulKind = PRSPEC_PROPID, .propid = id};
	IPropertyStorage *set;
	HRESULT result = IPropertySetStorage_Open(self->sets, &FMTID_Intshcut, STGM_READ | STGM_SHARE_EXCLUSIVE, &set);
	PropVariantInit(value);
	if (FAILED(result))
		return result;
	result = IPropertyStorage_ReadMultiple(set, 1, &which, value);
	IPropertyStorage_Release(set);
	return result;
}

static HRESULT property_put(shortcut *self, PROPID id, const PROPVARIANT *value)
{
	const PROPSPEC which = {.ulKind = PRSPEC_PROPID, .propid = id};
	IPropertyStorage *set;
	HRESULT result = IPropertySetStorage_Open(self->sets, &FMTID_Intshcut, STGM_READWRITE | STGM_SHARE_EXCLUSIVE, &set);
	if (FAILED(result))
		return result;
	result = IPropertyStorage_WriteMultiple(set, 1, &which, value, 0);
	if (SUCCEEDED(result))
		result = IPropertyStorage_Commit(set, STGC_DEFAULT);
	IPropertyStorage_Release(set);
	return result;
}

static HRESULT property_put_text(shortcut *self, PROPID id, const WCHAR *text)
{
	PROPVARIANT value;
	PropVariantInit(&value);
	if (text) {
		value.vt = VT_LPWSTR;
		value.pwszVal = (WCHAR *)text;
	}
	return property_put(self, id, &value);
}

/* ---- IUniformResourceLocator ---- */

static HRESULT WINAPI shortcut_query(IUniformResourceLocatorW *iface, REFIID riid, void **out)
{
	shortcut *const self = from_wide(iface);
	if (!out)
		return E_POINTER;
	if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IUniformResourceLocatorW))
		*out = iface;
	else if (IsEqualIID(riid, &IID_IUniformResourceLocatorA))
		*out = &self->IUniformResourceLocatorA_iface;
	else if (IsEqualIID(riid, &IID_IPersist) || IsEqualIID(riid, &IID_IPersistFile))
		*out = &self->IPersistFile_iface;
	else if (IsEqualIID(riid, &IID_IPropertySetStorage))
		return IPropertySetStorage_QueryInterface(self->sets, riid, out);
	else
		*out = NULL;
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&self->references);
	return S_OK;
}

static ULONG WINAPI shortcut_add_ref(IUniformResourceLocatorW *iface)
{
	return (ULONG)InterlockedIncrement(&from_wide(iface)->references);
}

static ULONG WINAPI shortcut_release(IUniformResourceLocatorW *iface)
{
	shortcut *const self = from_wide(iface);
	const ULONG left = (ULONG)InterlockedDecrement(&self->references);
	if (!left) {
		IPropertySetStorage_Release(self->sets);
		CoTaskMemFree(self->file);
		HeapFree(GetProcessHeap(), 0, self);
		InterlockedDecrement(&locks);
	}
	return left;
}

/* An address without a scheme gets one when the caller lets it be guessed; one that stays without is refused. */
static HRESULT WINAPI shortcut_set_url(IUniformResourceLocatorW *iface, const WCHAR *url, DWORD flags)
{
	shortcut *const self = from_wide(iface);
	WCHAR whole[INTERNET_MAX_URL_LENGTH];
	DWORD size = ARRAYSIZE(whole);
	HRESULT result;
	if (url && !PathIsURLW(url)) {
		DWORD apply = 0;
		if (flags & IURL_SETURL_FL_GUESS_PROTOCOL)
			apply |= URL_APPLY_GUESSSCHEME;
		if (flags & IURL_SETURL_FL_USE_DEFAULT_PROTOCOL)
			apply |= URL_APPLY_DEFAULT;
		if (!apply || UrlApplySchemeW(url, whole, &size, apply) != S_OK)
			return URL_E_INVALID_SYNTAX;
		url = whole;
	}
	if (SUCCEEDED(result = property_put_text(self, PID_IS_URL, url)))
		self->changed = TRUE;
	return result;
}

static HRESULT WINAPI shortcut_get_url(IUniformResourceLocatorW *iface, WCHAR **url)
{
	PROPVARIANT value;
	HRESULT result;
	if (!url)
		return E_POINTER;
	*url = NULL;
	if (FAILED(result = property_get(from_wide(iface), PID_IS_URL, &value)))
		return result;
	if (value.vt == VT_LPWSTR && value.pwszVal) {
		*url = value.pwszVal;
		return S_OK;
	}
	PropVariantClear(&value);
	return S_FALSE;
}

static HRESULT invoke(shortcut *self, HWND parent, const WCHAR *verb, DWORD flags)
{
	SHELLEXECUTEINFOW run = {.cbSize = sizeof run, .hwnd = parent, .nShow = SW_SHOWNORMAL};
	WCHAR *url;
	HRESULT result = shortcut_get_url(&self->IUniformResourceLocatorW_iface, &url);
	if (result != S_OK)
		return FAILED(result) ? result : E_FAIL;
	run.lpFile = url;
	run.lpVerb = flags & IURL_INVOKECOMMAND_FL_USE_DEFAULT_VERB ? NULL : verb;
	if (!(flags & IURL_INVOKECOMMAND_FL_ALLOW_UI))
		run.fMask |= SEE_MASK_FLAG_NO_UI;
	if (flags & IURL_INVOKECOMMAND_FL_DDEWAIT)
		run.fMask |= SEE_MASK_FLAG_DDEWAIT;
	result = ShellExecuteExW(&run) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
	CoTaskMemFree(url);
	return result;
}

static HRESULT WINAPI shortcut_invoke(IUniformResourceLocatorW *iface, URLINVOKECOMMANDINFOW *command)
{
	if (!command || command->dwcbSize < sizeof *command)
		return E_INVALIDARG;
	return invoke(from_wide(iface), command->hwndParent, command->pcszVerb, command->dwFlags);
}

static const IUniformResourceLocatorWVtbl wide_methods = {shortcut_query, shortcut_add_ref, shortcut_release, shortcut_set_url, shortcut_get_url, shortcut_invoke};

static HRESULT WINAPI narrow_query(IUniformResourceLocatorA *iface, REFIID riid, void **out)
{
	return shortcut_query(&from_narrow(iface)->IUniformResourceLocatorW_iface, riid, out);
}

static ULONG WINAPI narrow_add_ref(IUniformResourceLocatorA *iface) { return shortcut_add_ref(&from_narrow(iface)->IUniformResourceLocatorW_iface); }
static ULONG WINAPI narrow_release(IUniformResourceLocatorA *iface) { return shortcut_release(&from_narrow(iface)->IUniformResourceLocatorW_iface); }

static WCHAR *widen(const char *text)
{
	const int size = MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0);
	WCHAR *const wide = CoTaskMemAlloc(size * sizeof *wide);
	if (wide)
		MultiByteToWideChar(CP_ACP, 0, text, -1, wide, size);
	return wide;
}

static HRESULT WINAPI narrow_set_url(IUniformResourceLocatorA *iface, const char *url, DWORD flags)
{
	WCHAR *const wide = url ? widen(url) : NULL;
	HRESULT result = E_OUTOFMEMORY;
	if (wide || !url)
		result = shortcut_set_url(&from_narrow(iface)->IUniformResourceLocatorW_iface, wide, flags);
	CoTaskMemFree(wide);
	return result;
}

static HRESULT WINAPI narrow_get_url(IUniformResourceLocatorA *iface, char **url)
{
	WCHAR *wide;
	HRESULT result;
	if (!url)
		return E_POINTER;
	*url = NULL;
	result = shortcut_get_url(&from_narrow(iface)->IUniformResourceLocatorW_iface, &wide);
	if (result == S_OK) {
		const int size = WideCharToMultiByte(CP_ACP, 0, wide, -1, NULL, 0, NULL, NULL);
		if ((*url = CoTaskMemAlloc(size)))
			WideCharToMultiByte(CP_ACP, 0, wide, -1, *url, size, NULL, NULL);
		else
			result = E_OUTOFMEMORY;
		CoTaskMemFree(wide);
	}
	return result;
}

static HRESULT WINAPI narrow_invoke(IUniformResourceLocatorA *iface, URLINVOKECOMMANDINFOA *command)
{
	WCHAR *verb;
	HRESULT result;
	if (!command || command->dwcbSize < sizeof *command)
		return E_INVALIDARG;
	verb = command->pcszVerb ? widen(command->pcszVerb) : NULL;
	result = invoke(from_narrow(iface), command->hwndParent, verb, command->dwFlags);
	CoTaskMemFree(verb);
	return result;
}

static const IUniformResourceLocatorAVtbl narrow_methods = {narrow_query, narrow_add_ref, narrow_release, narrow_set_url, narrow_get_url, narrow_invoke};

/* ---- IPersistFile ---- */

static HRESULT WINAPI file_query(IPersistFile *iface, REFIID riid, void **out) { return shortcut_query(&from_file(iface)->IUniformResourceLocatorW_iface, riid, out); }
static ULONG WINAPI file_add_ref(IPersistFile *iface) { return shortcut_add_ref(&from_file(iface)->IUniformResourceLocatorW_iface); }
static ULONG WINAPI file_release(IPersistFile *iface) { return shortcut_release(&from_file(iface)->IUniformResourceLocatorW_iface); }

static HRESULT WINAPI file_class(IPersistFile *iface, CLSID *clsid)
{
	*clsid = CLSID_InternetShortcut;
	return S_OK;
}

static HRESULT WINAPI file_is_dirty(IPersistFile *iface) { return from_file(iface)->changed ? S_OK : S_FALSE; }

static HRESULT remember_file(shortcut *self, const WCHAR *name)
{
	WCHAR *kept;
	const HRESULT result = SHStrDupW(name, &kept);
	if (SUCCEEDED(result)) {
		CoTaskMemFree(self->file);
		self->file = kept;
	}
	return result;
}

static HRESULT WINAPI file_load(IPersistFile *iface, const WCHAR *name, DWORD mode)
{
	shortcut *const self = from_file(iface);
	WCHAR path[MAX_PATH], text[INTERNET_MAX_URL_LENGTH];
	HRESULT result;
	if (!name)
		return E_INVALIDARG;
	/* The functions for such files look for a name without a folder among those of the system. */
	if (!GetFullPathNameW(name, ARRAYSIZE(path), path, NULL))
		return HRESULT_FROM_WIN32(GetLastError());
	if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
		return HRESULT_FROM_WIN32(GetLastError());
	if (!GetPrivateProfileStringW(section, L"URL", NULL, text, ARRAYSIZE(text), path))
		return E_FAIL;
	if (FAILED(result = remember_file(self, path)) || FAILED(result = property_put_text(self, PID_IS_URL, text)))
		return result;
	if (GetPrivateProfileStringW(section, L"IconFile", NULL, text, ARRAYSIZE(text), path))
		result = property_put_text(self, PID_IS_ICONFILE, text);
	if (SUCCEEDED(result) && GetPrivateProfileStringW(section, L"IconIndex", NULL, text, ARRAYSIZE(text), path)) {
		PROPVARIANT value = {.vt = VT_I4};
		value.lVal = StrToIntW(text);
		result = property_put(self, PID_IS_ICONINDEX, &value);
	}
	self->changed = FALSE;
	return result;
}

static HRESULT write_text(shortcut *self, PROPID id, const WCHAR *key, const WCHAR *path)
{
	PROPVARIANT value;
	BOOL written = TRUE;
	WCHAR number[16];
	HRESULT result = property_get(self, id, &value);
	if (FAILED(result))
		return result;
	if (value.vt == VT_LPWSTR)
		written = WritePrivateProfileStringW(section, key, value.pwszVal, path);
	else if (value.vt == VT_I4) {
		wsprintfW(number, L"%d", value.lVal);
		written = WritePrivateProfileStringW(section, key, number, path);
	}
	result = written ? S_OK : HRESULT_FROM_WIN32(GetLastError());
	PropVariantClear(&value);
	return result;
}

static HRESULT WINAPI file_save(IPersistFile *iface, const WCHAR *name, BOOL remember)
{
	shortcut *const self = from_file(iface);
	WCHAR path[MAX_PATH];
	HRESULT result;
	if (!name && !(name = self->file))
		return E_INVALIDARG;
	if (!GetFullPathNameW(name, ARRAYSIZE(path), path, NULL))
		return HRESULT_FROM_WIN32(GetLastError());
	if (FAILED(result = write_text(self, PID_IS_URL, L"URL", path)) || FAILED(result = write_text(self, PID_IS_ICONFILE, L"IconFile", path)) ||
		FAILED(result = write_text(self, PID_IS_ICONINDEX, L"IconIndex", path)))
		return result;
	if (remember || name == self->file) {
		self->changed = FALSE;
		result = remember_file(self, path);
	}
	SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, path, NULL);
	return result;
}

static HRESULT WINAPI file_saved(IPersistFile *iface, const WCHAR *name) { return S_OK; }

static HRESULT WINAPI file_current(IPersistFile *iface, WCHAR **name)
{
	shortcut *const self = from_file(iface);
	if (!name)
		return E_POINTER;
	if (self->file)
		return SHStrDupW(self->file, name);
	*name = NULL;
	return S_FALSE;
}

static const IPersistFileVtbl file_methods = {file_query, file_add_ref, file_release, file_class, file_is_dirty, file_load, file_save, file_saved, file_current};

/* ---- making one ---- */

static HRESULT make_sets(IPropertySetStorage **out)
{
	IPropertyStorage *set;
	ILockBytes *bytes;
	IStorage *storage = NULL;
	HRESULT result = CreateILockBytesOnHGlobal(NULL, TRUE, &bytes);
	*out = NULL;
	if (FAILED(result))
		return result;
	result = StgCreateDocfileOnILockBytes(bytes, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &storage);
	ILockBytes_Release(bytes);
	if (FAILED(result))
		return result;
	result = IStorage_QueryInterface(storage, &IID_IPropertySetStorage, (void **)out);
	IStorage_Release(storage);
	if (SUCCEEDED(result) && FAILED(result = IPropertySetStorage_Create(*out, &FMTID_Intshcut, NULL, PROPSETFLAG_DEFAULT,
		STGM_READWRITE | STGM_SHARE_EXCLUSIVE | STGM_CREATE, &set))) {
		IPropertySetStorage_Release(*out);
		*out = NULL;
	} else if (SUCCEEDED(result))
		IPropertyStorage_Release(set);
	return result;
}

HRESULT create_shortcut(REFIID iid, void **out)
{
	shortcut *const made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made);
	HRESULT result;
	if (!made)
		return E_OUTOFMEMORY;
	if (FAILED(result = make_sets(&made->sets))) {
		HeapFree(GetProcessHeap(), 0, made);
		return result;
	}
	made->IUniformResourceLocatorW_iface.lpVtbl = &wide_methods;
	made->IUniformResourceLocatorA_iface.lpVtbl = &narrow_methods;
	made->IPersistFile_iface.lpVtbl = &file_methods;
	made->references = 1;
	InterlockedIncrement(&locks);
	result = shortcut_query(&made->IUniformResourceLocatorW_iface, iid, out);
	shortcut_release(&made->IUniformResourceLocatorW_iface);
	return result;
}

/* What rundll32.exe calls to open such a file. */
void WINAPI OpenURL(HWND parent, HINSTANCE instance, const char *command, int show)
{
	const HRESULT started = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	IUniformResourceLocatorW *link;
	WCHAR *const name = command ? widen(command) : NULL;
	if (name && SUCCEEDED(create_shortcut(&IID_IUniformResourceLocatorW, (void **)&link))) {
		shortcut *const self = from_wide(link);
		PathUnquoteSpacesW(name);
		if (SUCCEEDED(file_load(&self->IPersistFile_iface, name, STGM_READ)))
			invoke(self, parent, NULL, IURL_INVOKECOMMAND_FL_ALLOW_UI | IURL_INVOKECOMMAND_FL_USE_DEFAULT_VERB);
		link->lpVtbl->Release(link);
	}
	CoTaskMemFree(name);
	if (SUCCEEDED(started))
		CoUninitialize();
}
