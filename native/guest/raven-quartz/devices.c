/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: names of filters and devices, and the values that are kept about them. */
#include "devices.h"
#include "filter_data.h"
#include <olectl.h>
#include <vfw.h>

/* A filter that names itself, and one that the class of a category or the older registration names. */
static const WCHAR scheme[] = L"@device:sw:", managed_scheme[] = L"@device:cm:";

/* ---- the filters of the runtime ---- */

static const known_filter known[] = {
	{&CLSID_LegacyAmFilterCategory, &CLSID_VideoRendererDefault, L"{6BC1CFFA-8FC1-4261-AC22-CFB4CC38DB50}", L"Video Renderer", MERIT_PREFERRED + 1},
	{&CLSID_LegacyAmFilterCategory, &CLSID_VideoRenderer, L"{70E102B0-5556-11CE-97C0-00AA0055595A}", L"Video Renderer", MERIT_PREFERRED},
	{&CLSID_LegacyAmFilterCategory, &CLSID_VideoMixingRenderer9, L"{51B4ABF3-748F-4E3B-A276-C828330E926A}", L"Video Mixing Renderer 9", MERIT_DO_NOT_USE},
	{&CLSID_LegacyAmFilterCategory, &CLSID_AviSplitter, L"{1B544C20-FD0B-11CE-8C63-00AA0044B51E}", L"AVI Splitter", MERIT_NORMAL},
	{&CLSID_LegacyAmFilterCategory, &CLSID_MPEG1Splitter, L"{336475D0-942A-11CE-A870-00AA002FEAB5}", L"MPEG-I Stream Splitter", MERIT_NORMAL},
	{&CLSID_LegacyAmFilterCategory, &CLSID_AsyncReader, L"{E436EBB5-524F-11CE-9F53-0020AF0BA770}", L"File Source (Async.)", MERIT_UNLIKELY},
	{&CLSID_LegacyAmFilterCategory, &CLSID_AviDest, L"{E2510970-F137-11CE-8B67-00AA00A3F1A6}", L"AVI Mux", MERIT_DO_NOT_USE},
	{&CLSID_LegacyAmFilterCategory, &CLSID_FileWriter, L"{8596E5F0-0DA5-11D0-BD21-00A0C911CE86}", L"File writer", MERIT_DO_NOT_USE},
	{&CLSID_LegacyAmFilterCategory, &CLSID_InfTee, L"{F8388A40-D5BB-11D0-BE5A-0080C706568E}", L"Infinite Pin Tee Filter", MERIT_DO_NOT_USE},
	{&CLSID_LegacyAmFilterCategory, &CLSID_SmartTee, L"{CC58E280-8AA1-11D1-B3F1-00AA003761C5}", L"Smart Tee", MERIT_DO_NOT_USE},
	{&CLSID_LegacyAmFilterCategory, &CLSID_ACMWrapper, L"{6A08CF80-0E18-11CF-A24D-0020AFD79767}", L"ACM Wrapper", MERIT_NORMAL},
	{&CLSID_LegacyAmFilterCategory, &CLSID_AVIDec, L"{CF49D4E0-1115-11CE-B03A-0020AF0BA770}", L"AVI Decompressor", MERIT_NORMAL},
	{&CLSID_LegacyAmFilterCategory, &CLSID_Colour, L"{1643E180-90F5-11CE-97D5-00AA0055595A}", L"Color Space Converter", MERIT_UNLIKELY + 1},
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
	/* It was registered through the older interface, and the instance is its class. */
	BOOL older;
	/* It is a codec of Video for Windows that packs pictures, and the instance is its code of four characters. */
	BOOL codec;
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

/* The class of such a filter names it, or its identifier does. */
static HRESULT older_value(const device *self, const WCHAR *name, VARIANT *out)
{
	WCHAR path[256] = L"CLSID\\", text[256];
	DWORD size = sizeof text;
	BYTE *bytes;
	void *into;
	lstrcatW(path, self->instance);
	if (!lstrcmpiW(name, L"CLSID"))
		return give_text(self->instance, out);
	if (!lstrcmpiW(name, L"FriendlyName"))
		return give_text(!RegGetValueW(HKEY_CLASSES_ROOT, path, NULL, RRF_RT_REG_SZ, NULL, text, &size) && *text ? text : self->instance, out);
	if (lstrcmpiW(name, L"FilterData"))
		return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
	HRESULT status = pack_older_filter(path, &bytes, &size);
	if (FAILED(status))
		return status;
	out->vt = VT_ARRAY | VT_UI1;
	if (!(out->parray = SafeArrayCreateVector(VT_UI1, 0, size))) {
		out->vt = VT_EMPTY;
		status = E_OUTOFMEMORY;
	} else if (SUCCEEDED(status = SafeArrayAccessData(out->parray, &into))) {
		memcpy(into, bytes, size);
		SafeArrayUnaccessData(out->parray);
	}
	LocalFree(bytes);
	return status;
}

/* The codec tells its name when it is asked itself; what is installed is a file. */
static BOOL about_codec(const WCHAR *instance, ICINFO *out)
{
	DWORD handler = mmioFOURCC(' ', ' ', ' ', ' ');
	for (UINT at = 0; at < 4 && instance[at]; ++at)
		((char *)&handler)[at] = (char)instance[at];
	const HIC codec = ICOpen(ICTYPE_VIDEO, handler, ICMODE_COMPRESS);
	if (!codec)
		return FALSE;
	const BOOL told = ICGetInfo(codec, out, sizeof *out) != 0;
	ICClose(codec);
	return told;
}

static HRESULT codec_value(const device *self, const WCHAR *name, VARIANT *out)
{
	WCHAR text[40];
	ICINFO about;
	if (!lstrcmpiW(name, L"FccHandler"))
		return give_text(self->instance, out);
	if (!lstrcmpiW(name, L"CLSID"))
		return StringFromGUID2(&CLSID_AVICo, text, ARRAYSIZE(text)), give_text(text, out);
	if (lstrcmpiW(name, L"FriendlyName"))
		return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
	return give_text(about_codec(self->instance, &about) && *about.szDescription ? about.szDescription : self->instance, out);
}

static HRESULT value_of(const device *self, const WCHAR *name, VARIANT *out)
{
	WCHAR path[256];
	HRESULT status;
	HKEY key;
	if (self->known)
		return known_value(self->known, name, out);
	if (self->older)
		return older_value(self, name, out);
	if (self->codec)
		return codec_value(self, name, out);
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

static HRESULT WINAPI bag_write(IPropertyBag *self, LPCOLESTR name, VARIANT *value)
{
	const device *const mine = of_bag(self);
	WCHAR path[256];
	HRESULT status;
	HKEY key;
	if (!name || !value)
		return E_POINTER;
	if (mine->known || mine->older || mine->codec)
		return E_ACCESSDENIED;
	key_of(&mine->category, mine->instance, path);
	if (FAILED(status = registry_result(RegCreateKeyExW(HKEY_CLASSES_ROOT, path, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL))))
		return status;
	if (value->vt == VT_BSTR)
		status = registry_result(RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)value->bstrVal, SysStringByteLen(value->bstrVal) + sizeof(WCHAR)));
	else if (value->vt == VT_I4)
		status = registry_result(RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE *)&value->lVal, sizeof value->lVal));
	else if (value->vt == (VT_ARRAY | VT_UI1)) {
		void *bytes;
		LONG last;
		SafeArrayGetUBound(value->parray, 1, &last);
		if (SUCCEEDED(status = SafeArrayAccessData(value->parray, &bytes))) {
			status = registry_result(RegSetValueExW(key, name, 0, REG_BINARY, bytes, last + 1));
			SafeArrayUnaccessData(value->parray);
		}
	} else
		status = E_INVALIDARG;
	RegCloseKey(key);
	return status;
}

static IPropertyBagVtbl bag_table = {bag_query, bag_reference, bag_release, bag_read, bag_write};

/* ---- IMoniker ---- */

static HRESULT WINAPI face_class(IMoniker *self, CLSID *out) { return (void)self, out ? (*out = CLSID_CDeviceMoniker, S_OK) : E_POINTER; }
static HRESULT WINAPI face_dirty(IMoniker *self) { return (void)self, S_FALSE; }
static HRESULT WINAPI face_load(IMoniker *self, IStream *from) { return (void)self, (void)from, E_NOTIMPL; }
static HRESULT WINAPI face_save(IMoniker *self, IStream *to, BOOL clear) { return (void)self, (void)to, (void)clear, STG_E_CANTSAVE; }
static HRESULT WINAPI face_size(IMoniker *self, ULARGE_INTEGER *out) { return (void)self, (void)out, E_NOTIMPL; }

static HRESULT WINAPI face_bind(IMoniker *self, IBindCtx *context, IMoniker *left, REFIID iid, void **out)
{
	IPersistPropertyBag *kept;
	VARIANT value;
	CLSID identity;
	HRESULT status;
	(void)context;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (left)
		return E_NOTIMPL;
	if (FAILED(status = read_value(self, L"CLSID", &value)))
		return status;
	status = value.vt == VT_BSTR ? CLSIDFromString(value.bstrVal, &identity) : E_FAIL;
	VariantClear(&value);
	if (FAILED(status) || FAILED(status = CoCreateInstance(&identity, NULL, CLSCTX_ALL, iid, out)))
		return status;
	/* One class may stand for several devices and finds in the values which one it is. */
	if (SUCCEEDED(IUnknown_QueryInterface((IUnknown *)*out, &IID_IPersistPropertyBag, (void **)&kept))) {
		IPersistPropertyBag_Load(kept, &of_face(self)->bag, NULL);
		IPersistPropertyBag_Release(kept);
	}
	return S_OK;
}

static HRESULT WINAPI face_store(IMoniker *self, IBindCtx *context, IMoniker *left, REFIID iid, void **out)
{
	(void)context;
	if (!out)
		return E_POINTER;
	*out = NULL;
	return left ? MK_E_NOSTORAGE : same(iid, &IID_IPropertyBag) || same(iid, &IID_IUnknown) ? query_device(of_face(self), &IID_IPropertyBag, out) : MK_E_NOSTORAGE;
}

static HRESULT WINAPI face_reduce(IMoniker *self, IBindCtx *context, DWORD how, IMoniker **left, IMoniker **out)
{
	(void)context, (void)how;
	if (left)
		*left = NULL;
	if (!out)
		return E_POINTER;
	*out = self;
	face_reference(self);
	return MK_S_REDUCED_TO_SELF;
}

static HRESULT WINAPI face_compose(IMoniker *self, IMoniker *right, BOOL only, IMoniker **out)
{
	return (void)self, (void)right, (void)only, out ? (*out = NULL, E_NOTIMPL) : E_POINTER;
}

static HRESULT WINAPI face_parts(IMoniker *self, BOOL forward, IEnumMoniker **out)
{
	return (void)self, (void)forward, out ? (*out = NULL, S_OK) : E_POINTER;
}

static HRESULT WINAPI face_name(IMoniker *self, IBindCtx *context, IMoniker *left, LPOLESTR *out)
{
	const device *const mine = of_face(self);
	(void)context, (void)left;
	if (!out)
		return E_POINTER;
	if (!(*out = CoTaskMemAlloc((ARRAYSIZE(scheme) + 40 + lstrlenW(mine->instance)) * sizeof **out)))
		return E_OUTOFMEMORY;
	lstrcpyW(*out, mine->older || mine->codec ? managed_scheme : scheme);
	StringFromGUID2(&mine->category, *out + lstrlenW(*out), 40);
	lstrcatW(*out, L"\\");
	lstrcatW(*out, mine->instance);
	return S_OK;
}

static HRESULT WINAPI face_equal(IMoniker *self, IMoniker *other)
{
	WCHAR *mine, *theirs;
	HRESULT status;
	if (!other)
		return E_POINTER;
	if (FAILED(IMoniker_GetDisplayName(other, NULL, NULL, &theirs)))
		return S_FALSE;
	if (SUCCEEDED(status = face_name(self, NULL, NULL, &mine))) {
		status = lstrcmpiW(mine, theirs) ? S_FALSE : S_OK;
		CoTaskMemFree(mine);
	}
	CoTaskMemFree(theirs);
	return status;
}

static HRESULT WINAPI face_hash(IMoniker *self, DWORD *out)
{
	const WCHAR *at = of_face(self)->instance;
	if (!out)
		return E_POINTER;
	for (*out = of_face(self)->category.Data1; *at; ++at)
		*out = *out * 31 + (WCHAR)(ULONG_PTR)CharUpperW((WCHAR *)(ULONG_PTR)*at);
	return S_OK;
}

static HRESULT WINAPI face_running(IMoniker *self, IBindCtx *context, IMoniker *left, IMoniker *newly)
{
	return (void)self, (void)context, (void)left, (void)newly, E_NOTIMPL;
}

static HRESULT WINAPI face_changed(IMoniker *self, IBindCtx *context, IMoniker *left, FILETIME *out)
{
	return (void)self, (void)context, (void)left, (void)out, MK_E_UNAVAILABLE;
}

static HRESULT WINAPI face_inverse(IMoniker *self, IMoniker **out) { return (void)self, out ? (*out = NULL, MK_E_NOINVERSE) : E_POINTER; }
static HRESULT WINAPI face_common(IMoniker *self, IMoniker *other, IMoniker **out) { return (void)self, (void)other, out ? (*out = NULL, MK_E_NOPREFIX) : E_POINTER; }
static HRESULT WINAPI face_relative(IMoniker *self, IMoniker *other, IMoniker **out) { return (void)self, (void)other, out ? (*out = NULL, E_NOTIMPL) : E_POINTER; }

static HRESULT WINAPI face_parse(IMoniker *self, IBindCtx *context, IMoniker *left, LPOLESTR text, ULONG *used, IMoniker **out)
{
	(void)self, (void)context, (void)left;
	if (!text || !used || !out)
		return E_POINTER;
	*used = 0;
	*out = NULL;
	return MK_E_SYNTAX;
}

static HRESULT WINAPI face_system(IMoniker *self, DWORD *out) { return (void)self, out ? (*out = MKSYS_NONE, S_FALSE) : E_POINTER; }

static IMonikerVtbl face_table = {face_query, face_reference, face_release, face_class, face_dirty, face_load, face_save, face_size, face_bind, face_store,
	face_reduce, face_compose, face_parts, face_equal, face_hash, face_running, face_changed, face_inverse, face_common, face_relative, face_name, face_parse,
	face_system};

HRESULT make_moniker(REFGUID category, const WCHAR *instance, const known_filter *of_runtime, IMoniker **out)
{
	device *const made = LocalAlloc(LPTR, sizeof *made);
	*out = NULL;
	if (!made)
		return E_OUTOFMEMORY;
	made->face.lpVtbl = &face_table;
	made->bag.lpVtbl = &bag_table;
	made->references = 1;
	made->category = *category;
	made->known = of_runtime;
	lstrcpynW(made->instance, instance, ARRAYSIZE(made->instance));
	*out = &made->face;
	return S_OK;
}

static HRESULT make_older(const WCHAR *instance, IMoniker **out)
{
	const HRESULT status = make_moniker(&CLSID_LegacyAmFilterCategory, instance, NULL, out);
	if (SUCCEEDED(status))
		of_face(*out)->older = TRUE;
	return status;
}

static HRESULT make_codec(const WCHAR *instance, IMoniker **out)
{
	const HRESULT status = make_moniker(&CLSID_VideoCompressorCategory, instance, NULL, out);
	if (SUCCEEDED(status))
		of_face(*out)->codec = TRUE;
	return status;
}

HRESULT parse_moniker(const WCHAR *text, IMoniker **out)
{
	const WCHAR *at = text + ARRAYSIZE(scheme) - 1;
	WCHAR category[39];
	GUID identity;
	ULONG index;
	*out = NULL;
	/* The devices the system makes itself are named with "cm". */
	if (lstrlenW(text) < (int)ARRAYSIZE(scheme) + 38 || CompareStringOrdinal(text, 8, scheme, 8, TRUE) != CSTR_EQUAL || text[10] != L':' || at[38] != L'\\')
		return MK_E_SYNTAX;
	lstrcpynW(category, at, ARRAYSIZE(category));
	if (FAILED(CLSIDFromString(category, &identity)))
		return MK_E_SYNTAX;
	at += 39;
	if (text[8] == managed_scheme[8] && same(&identity, &CLSID_LegacyAmFilterCategory))
		return make_older(at, out);
	if (text[8] == managed_scheme[8] && same(&identity, &CLSID_VideoCompressorCategory))
		return make_codec(at, out);
	for (index = 0; index < ARRAYSIZE(known); ++index)
		if (same(known[index].category, &identity) && !lstrcmpiW(known[index].instance, at))
			return make_moniker(&identity, at, &known[index], out);
	return make_moniker(&identity, at, NULL, out);
}

/* ---- lists ---- */

typedef struct {
	IEnumMoniker face;
	LONG references;
	IMoniker **monikers;
	ULONG count, at;
} row;

static ULONG reference_row(row *self) { return InterlockedIncrement(&self->references); }

static ULONG release_row(row *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	while (self->count) {
		IMoniker *const one = self->monikers[--self->count];
		IMoniker_Release(one);
	}
	LocalFree(self->monikers);
	LocalFree(self);
	return 0;
}

static HRESULT query_row(row *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IEnumMoniker) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	reference_row(self);
	return S_OK;
}

static row *of_row(IEnumMoniker *self) { return CONTAINING_RECORD(self, row, face); }
static HRESULT WINAPI row_query(IEnumMoniker *self, REFIID iid, void **out) { return query_row(of_row(self), iid, out); }
static ULONG WINAPI row_reference(IEnumMoniker *self) { return reference_row(of_row(self)); }
static ULONG WINAPI row_release(IEnumMoniker *self) { return release_row(of_row(self)); }

static HRESULT WINAPI row_next(IEnumMoniker *self, ULONG wanted, IMoniker **out, ULONG *given)
{
	row *const mine = of_row(self);
	ULONG count = 0;
	if (!out || (wanted > 1 && !given))
		return E_POINTER;
	for (; count < wanted && mine->at < mine->count; ++count) {
		out[count] = mine->monikers[mine->at++];
		IMoniker_AddRef(out[count]);
	}
	if (given)
		*given = count;
	return count == wanted ? S_OK : S_FALSE;
}

static HRESULT WINAPI row_skip(IEnumMoniker *self, ULONG count)
{
	row *const mine = of_row(self);
	const BOOL enough = count <= mine->count - mine->at;
	mine->at = enough ? mine->at + count : mine->count;
	return enough ? S_OK : S_FALSE;
}

static HRESULT WINAPI row_reset(IEnumMoniker *self) { return of_row(self)->at = 0, S_OK; }

static HRESULT WINAPI row_clone(IEnumMoniker *self, IEnumMoniker **out)
{
	const row *const mine = of_row(self);
	IMoniker **copies;
	HRESULT status;
	ULONG index;
	if (!out)
		return E_POINTER;
	if (!(copies = LocalAlloc(LPTR, (mine->count + 1) * sizeof *copies)))
		return E_OUTOFMEMORY;
	for (index = 0; index < mine->count; ++index) {
		copies[index] = mine->monikers[index];
		IMoniker_AddRef(copies[index]);
	}
	if (SUCCEEDED(status = list_monikers(copies, mine->count, out)))
		of_row(*out)->at = mine->at;
	return status;
}

static IEnumMonikerVtbl row_table = {row_query, row_reference, row_release, row_next, row_skip, row_reset, row_clone};

HRESULT list_monikers(IMoniker **monikers, ULONG count, IEnumMoniker **out)
{
	row *const made = LocalAlloc(LPTR, sizeof *made);
	*out = NULL;
	if (!made) {
		while (count) {
			IMoniker *const one = monikers[--count];
			IMoniker_Release(one);
		}
		LocalFree(monikers);
		return E_OUTOFMEMORY;
	}
	made->face.lpVtbl = &row_table;
	made->references = 1;
	made->monikers = monikers;
	made->count = count;
	*out = &made->face;
	return S_OK;
}

/* The installed codecs that pack pictures: how many there may be, or those there are. */
static ULONG gather_codecs(IMoniker **out)
{
	ULONG count = 0;
	ICINFO about;
	for (DWORD index = 0; index < 256 && ICInfo(ICTYPE_VIDEO, index, &about); ++index) {
		WCHAR instance[5] = {0};
		if (!out) {
			++count;
			continue;
		}
		for (UINT at = 0; at < 4; ++at)
			instance[at] = ((const BYTE *)&about.fccHandler)[at];
		if (about_codec(instance, &about) && SUCCEEDED(make_codec(instance, &out[count])))
			++count;
	}
	return count;
}

HRESULT gather(REFGUID category, IMoniker ***out, ULONG *count)
{
	WCHAR path[256], instance[160];
	DWORD kept = 0, older = 0, index;
	HKEY key = NULL, older_key = NULL;
	IMoniker **found;
	const BOOL codecs = same(category, &CLSID_VideoCompressorCategory);
	*count = 0;
	key_of(category, NULL, path);
	if (!RegOpenKeyExW(HKEY_CLASSES_ROOT, path, 0, KEY_READ, &key))
		RegQueryInfoKeyW(key, NULL, NULL, NULL, &kept, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
	if (same(category, &CLSID_LegacyAmFilterCategory) && !RegOpenKeyExW(HKEY_CLASSES_ROOT, L"Filter", 0, KEY_READ, &older_key))
		RegQueryInfoKeyW(older_key, NULL, NULL, NULL, &older, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
	if ((*out = found = LocalAlloc(LPTR, (ARRAYSIZE(known) + kept + older + (codecs ? gather_codecs(NULL) : 0) + 1) * sizeof *found))) {
		for (index = 0; index < ARRAYSIZE(known); ++index)
			if (same(known[index].category, category) && SUCCEEDED(make_moniker(category, known[index].instance, &known[index], &found[*count])))
				++*count;
		for (index = 0; index < kept; ++index) {
			DWORD size = ARRAYSIZE(instance);
			if (!RegEnumKeyExW(key, index, instance, &size, NULL, NULL, NULL, NULL) && SUCCEEDED(make_moniker(category, instance, NULL, &found[*count])))
				++*count;
		}
		for (index = 0; index < older; ++index) {
			DWORD size = ARRAYSIZE(instance);
			GUID identity;
			if (!RegEnumKeyExW(older_key, index, instance, &size, NULL, NULL, NULL, NULL) && SUCCEEDED(CLSIDFromString(instance, &identity)) &&
				SUCCEEDED(make_older(instance, &found[*count])))
				++*count;
		}
		if (codecs)
			*count += gather_codecs(found + *count);
	}
	if (older_key)
		RegCloseKey(older_key);
	if (key)
		RegCloseKey(key);
	return found ? S_OK : E_OUTOFMEMORY;
}
