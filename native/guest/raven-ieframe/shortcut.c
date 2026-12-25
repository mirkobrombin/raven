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
