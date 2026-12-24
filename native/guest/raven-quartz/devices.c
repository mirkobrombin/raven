/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: names of filters and devices, and the values that are kept about them. */
#include "devices.h"
#include <olectl.h>

static const WCHAR scheme[] = L"@device:sw:";

/* ---- the filters of the runtime ---- */

static const known_filter known[] = {
	{&CLSID_LegacyAmFilterCategory, &CLSID_VideoRendererDefault, L"{6BC1CFFA-8FC1-4261-AC22-CFB4CC38DB50}", L"Video Renderer", MERIT_PREFERRED + 1},
	{&CLSID_LegacyAmFilterCategory, &CLSID_VideoRenderer, L"{70E102B0-5556-11CE-97C0-00AA0055595A}", L"Video Renderer", MERIT_PREFERRED},
	{&CLSID_LegacyAmFilterCategory, &CLSID_VideoMixingRenderer9, L"{51B4ABF3-748F-4E3B-A276-C828330E926A}", L"Video Mixing Renderer 9", MERIT_DO_NOT_USE},
	{&CLSID_LegacyAmFilterCategory, &CLSID_AviSplitter, L"{1B544C20-FD0B-11CE-8C63-00AA0044B51E}", L"AVI Splitter", MERIT_NORMAL},
	{&CLSID_LegacyAmFilterCategory, &CLSID_MPEG1Splitter, L"{336475D0-942A-11CE-A870-00AA002FEAB5}", L"MPEG-I Stream Splitter", MERIT_NORMAL},
	{&CLSID_LegacyAmFilterCategory, &CLSID_AsyncReader, L"{E436EBB5-524F-11CE-9F53-0020AF0BA770}", L"File Source (Async.)", MERIT_UNLIKELY},
	{&CLSID_AudioRendererCategory, &CLSID_DSoundRender, L"Default DirectSound Device", L"Default DirectSound Device", MERIT_PREFERRED}
};

const known_filter *known_filters(ULONG *count) { return *count = ARRAYSIZE(known), known; }

void key_of(REFGUID category, const WCHAR *instance, WCHAR out[256])
{
	lstrcpyW(out, L"CLSID\\");
	StringFromGUID2(category, out + lstrlenW(out), 40);
	lstrcatW(out, L"\\Instance");
	if (instance) {
		lstrcatW(out, L"\\");
		lstrcpynW(out + lstrlenW(out), instance, 256 - lstrlenW(out));
	}
}

/* ---- the name of a filter ---- */

typedef struct {
	IMoniker face;
	IPropertyBag bag;
	LONG references;
	GUID category;
	const known_filter *known;
	WCHAR instance[160];
} device;

static ULONG reference_device(device *self) { return InterlockedIncrement(&self->references); }

static ULONG release_device(device *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left)
		LocalFree(self);
	return left;
}

static HRESULT query_device(device *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IMoniker) || same(iid, &IID_IPersistStream) || same(iid, &IID_IPersist) ? (void *)&self->face :
		same(iid, &IID_IPropertyBag) ? (void *)&self->bag : NULL;
	if (!*out)
		return E_NOINTERFACE;
	reference_device(self);
	return S_OK;
}

FACE_OF(device, IMoniker, face, query_device, reference_device, release_device)
FACE_OF(device, IPropertyBag, bag, query_device, reference_device, release_device)

/* ---- values ---- */

static HRESULT give_text(const WCHAR *text, VARIANT *out)
{
	out->vt = VT_BSTR;
	return (out->bstrVal = SysAllocString(text)) ? S_OK : E_OUTOFMEMORY;
}

static HRESULT known_value(const known_filter *filter, const WCHAR *name, VARIANT *out)
{
	WCHAR text[40];
	if (!lstrcmpiW(name, L"FriendlyName"))
		return give_text(filter->name, out);
	if (!lstrcmpiW(name, L"CLSID"))
		return StringFromGUID2(filter->identity, text, ARRAYSIZE(text)), give_text(text, out);
	return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
}

static HRESULT kept_value(HKEY key, const WCHAR *name, VARIANT *out)
{
	DWORD kind, size = 0;
	BYTE *bytes;
	void *into;
	HRESULT status = registry_result(RegQueryValueExW(key, name, NULL, &kind, NULL, &size));
	if (FAILED(status))
		return status;
	if (!(bytes = LocalAlloc(LPTR, size + sizeof(WCHAR))))
		return E_OUTOFMEMORY;
	if (SUCCEEDED(status = registry_result(RegQueryValueExW(key, name, NULL, &kind, bytes, &size))))
		switch (kind) {
		case REG_SZ: case REG_EXPAND_SZ:
			status = give_text((const WCHAR *)bytes, out);
			break;
		case REG_DWORD:
			out->vt = VT_I4;
			out->lVal = *(const LONG *)bytes;
			break;
		case REG_BINARY:
			if (!(out->parray = SafeArrayCreateVector(VT_UI1, 0, size))) {
				status = E_OUTOFMEMORY;
				break;
			}
			out->vt = VT_ARRAY | VT_UI1;
			if (SUCCEEDED(status = SafeArrayAccessData(out->parray, &into))) {
				memcpy(into, bytes, size);
				SafeArrayUnaccessData(out->parray);
			}
			break;
		default:
			status = E_FAIL;
		}
	LocalFree(bytes);
	return status;
}

static HRESULT value_of(const device *self, const WCHAR *name, VARIANT *out)
{
	WCHAR path[256];
	HRESULT status;
	HKEY key;
	if (self->known)
		return known_value(self->known, name, out);
	key_of(&self->category, self->instance, path);
	if (FAILED(status = registry_result(RegOpenKeyExW(HKEY_CLASSES_ROOT, path, 0, KEY_READ, &key))))
		return status;
	status = kept_value(key, name, out);
	RegCloseKey(key);
	return status;
}

HRESULT read_value(IMoniker *moniker, const WCHAR *name, VARIANT *out)
{
	VariantInit(out);
	return value_of(of_face(moniker), name, out);
}

static HRESULT WINAPI bag_read(IPropertyBag *self, LPCOLESTR name, VARIANT *out, IErrorLog *log)
{
	VARIANT value;
	HRESULT status;
	(void)log;
	if (!name || !out)
		return E_POINTER;
	VariantInit(&value);
	if (FAILED(status = value_of(of_bag(self), name, &value)))
		return status;
	/* A program may say which type it wants. */
	if (out->vt != VT_EMPTY && out->vt != value.vt) {
		status = VariantChangeType(out, &value, 0, out->vt);
		VariantClear(&value);
		return status;
	}
	*out = value;
	return S_OK;
}
