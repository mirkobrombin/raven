/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the filter mapper, which registers the filters of installers and finds the ones that take a kind of media. */
#include "devices.h"
#include "graph.h"
#include <olectl.h>

/* ---- the data of a filter in the registry ---- */

/* How FilterData starts: then come the pins, each with its types and media, and the identifiers those point at. */
typedef struct {
	DWORD version, merit, pins, unused;
} data_head;

typedef struct {
	char mark[4];
	DWORD flags, instances, types, media, category;
} data_pin;

typedef struct {
	char mark[4];
	DWORD unused, major, minor;
} data_type;

enum { HAS_OUTPUT = REG_PINFLAG_B_OUTPUT, SHOWS = REG_PINFLAG_B_RENDERER };

typedef struct {
	const BYTE *bytes;
	DWORD size, at, pins;
} reader;

/* A part of the data that lies inside of it, or NULL. */
static const void *part(const reader *self, DWORD at, DWORD size) { return size <= self->size && at <= self->size - size ? self->bytes + at : NULL; }

static const data_pin *next_pin(reader *self, const data_type **types)
{
	const data_pin *pin;
	if (!self->pins || !(pin = part(self, self->at, sizeof *pin)) || pin->types > self->size / sizeof **types || pin->media > self->size / sizeof(DWORD))
		return NULL;
	--self->pins;
	self->at += sizeof *pin;
	*types = part(self, self->at, pin->types * sizeof **types);
	self->at += pin->types * sizeof **types + pin->media * sizeof(DWORD) + (pin->category ? sizeof(DWORD) : 0);
	return *types || !pin->types ? pin : NULL;
}

static BOOL covers(const GUID *kept, const GUID *wanted, BOOL exact)
{
	return same(kept, wanted) || (!exact && (same(kept, &GUID_NULL) || same(wanted, &GUID_NULL)));
}

/* Whether the pin takes one of the types, which come in pairs. */
static BOOL takes(const reader *self, const data_pin *pin, const data_type *types, const GUID *wanted, DWORD count, BOOL exact)
{
	DWORD index, pair;
	if (!count)
		return TRUE;
	for (index = 0; index < pin->types; ++index) {
		const GUID *const major = part(self, types[index].major, sizeof *major), *const minor = part(self, types[index].minor, sizeof *minor);
		for (pair = 0; major && minor && pair < count; ++pair)
			if (covers(major, wanted + 2 * pair, exact) && covers(minor, wanted + 2 * pair + 1, exact))
				return TRUE;
	}
	return FALSE;
}

typedef struct {
	BOOL exact, needs_input, shows, needs_output;
	DWORD least, inputs, outputs;
	const GUID *input_types, *output_types;
} search;

/* The merit of the filter when it does what is looked for, and 0 when it does not. */
static DWORD judge(const BYTE *bytes, DWORD size, const search *wanted)
{
	reader data = {bytes, size, sizeof(data_head), 0};
	const data_head *const head = part(&data, 0, sizeof *head);
	const data_type *types;
	const data_pin *pin;
	BOOL input = !wanted->needs_input, output = !wanted->needs_output, shows = !wanted->shows;
	if (!head || head->merit < wanted->least)
		return 0;
	data.pins = head->pins;
	while ((pin = next_pin(&data, &types)))
		if (pin->flags & HAS_OUTPUT)
			output |= takes(&data, pin, types, wanted->output_types, wanted->outputs, wanted->exact);
		else if (takes(&data, pin, types, wanted->input_types, wanted->inputs, wanted->exact)) {
			input = TRUE;
			shows |= (pin->flags & SHOWS) != 0;
		}
	return input && output && shows ? max(head->merit, 1) : 0;
}

static DWORD merit_of(IMoniker *moniker, const search *wanted)
{
	VARIANT value;
	void *bytes;
	LONG last;
	DWORD merit = 0;
	if (FAILED(read_value(moniker, L"FilterData", &value)))
		return 0;
	if (value.vt == (VT_ARRAY | VT_UI1) && SUCCEEDED(SafeArrayGetUBound(value.parray, 1, &last)) && SUCCEEDED(SafeArrayAccessData(value.parray, &bytes))) {
		merit = judge(bytes, last + 1, wanted);
		SafeArrayUnaccessData(value.parray);
	}
	VariantClear(&value);
	return merit;
}

/* The filters that were registered and fit, the best first. */
static HRESULT look_for(const search *wanted, IMoniker ***out, ULONG *count)
{
	IMoniker **found;
	DWORD *merits;
	ULONG all, index, at, kept = 0;
	const HRESULT status = gather(&CLSID_LegacyAmFilterCategory, &found, &all);
	*count = 0;
	if (FAILED(status))
		return status;
	if (!(merits = LocalAlloc(LPTR, (all + 1) * sizeof *merits)))
		all = 0;
	for (index = 0; index < all; ++index) {
		IMoniker *const one = found[index];
		const DWORD merit = merit_of(one, wanted);
		if (!merit) {
			IMoniker_Release(one);
			continue;
		}
		for (at = kept++; at && merits[at - 1] < merit; --at) {
			merits[at] = merits[at - 1];
			found[at] = found[at - 1];
		}
		merits[at] = merit;
		found[at] = one;
	}
	LocalFree(merits);
	*out = found;
	*count = kept;
	return S_OK;
}

HRESULT registered_filter(const AM_MEDIA_TYPE *type, ULONG index, CLSID *out)
{
	const GUID pair[] = {type->majortype, type->subtype};
	const search wanted = {.needs_input = TRUE, .inputs = 1, .input_types = pair, .least = MERIT_DO_NOT_USE + 1};
	IMoniker **found;
	ULONG count, at;
	VARIANT value;
	HRESULT status = look_for(&wanted, &found, &count);
	if (FAILED(status))
		return status;
	status = S_FALSE;
	if (index < count) {
		*out = GUID_NULL;
		if (SUCCEEDED(read_value(found[index], L"CLSID", &value)) && value.vt == VT_BSTR)
			CLSIDFromString(value.bstrVal, out);
		VariantClear(&value);
		status = S_OK;
	}
	for (at = 0; at < count; ++at)
		IMoniker_Release(found[at]);
	LocalFree(found);
	return status;
}

/* ---- writing the data ---- */

/* Both versions of the description of a pin, as one. */
typedef struct {
	DWORD flags, instances, types, media;
	const REGPINTYPES *type;
	const REGPINMEDIUM *medium;
	const CLSID *category;
} pin_about;

static pin_about about_pin(const REGFILTER2 *filter, ULONG index)
{
	if (filter->dwVersion == 1) {
		const REGFILTERPINS *const pin = &filter->rgPins[index];
		const DWORD flags = (pin->bRendered ? REG_PINFLAG_B_RENDERER : 0) | (pin->bOutput ? REG_PINFLAG_B_OUTPUT : 0) |
			(pin->bZero ? REG_PINFLAG_B_ZERO : 0) | (pin->bMany ? REG_PINFLAG_B_MANY : 0);
		return (pin_about){flags, pin->bMany ? 0 : 1, pin->nMediaTypes, 0, pin->lpMediaType, NULL, NULL};
	} else {
		const REGFILTERPINS2 *const pin = &filter->rgPins2[index];
		return (pin_about){pin->dwFlags, pin->cInstances, pin->nMediaTypes, pin->nMediums, pin->lpMediaType, pin->lpMedium, pin->clsPinCategory};
	}
}

/* Puts something behind the other pool entries, unless it is there, and gives its place. */
static DWORD pool(BYTE *bytes, DWORD start, DWORD *end, const void *one, DWORD size)
{
	DWORD at;
	for (at = start; at + size <= *end; at += sizeof(DWORD))
		if (!memcmp(bytes + at, one, size))
			return at;
	memcpy(bytes + *end, one, size);
	at = *end;
	*end += size;
	return at;
}

static HRESULT pack(const REGFILTER2 *filter, BYTE **out, DWORD *size)
{
	DWORD index, inner, at = sizeof(data_head), room = sizeof(data_head), start, end;
	BYTE *bytes;
	for (index = 0; index < filter->cPins; ++index) {
		const pin_about pin = about_pin(filter, index);
		at += sizeof(data_pin) + pin.types * sizeof(data_type) + (pin.media + !!pin.category) * sizeof(DWORD);
		room += pin.types * 2 * sizeof(GUID) + pin.media * sizeof(REGPINMEDIUM) + sizeof(GUID);
	}
	if (!(*out = bytes = LocalAlloc(LPTR, at + room)))
		return E_OUTOFMEMORY;
	*(data_head *)bytes = (data_head){2, filter->dwMerit, filter->cPins, 0};
	start = end = at;
	at = sizeof(data_head);
	for (index = 0; index < filter->cPins; ++index) {
		const pin_about pin = about_pin(filter, index);
		*(data_pin *)(bytes + at) = (data_pin){{'0' + index % 10, 'p', 'i', '3'}, pin.flags, pin.instances, pin.types, pin.media, pin.category != NULL};
		at += sizeof(data_pin);
		for (inner = 0; inner < pin.types; ++inner, at += sizeof(data_type)) {
			const GUID *const major = pin.type[inner].clsMajorType ? pin.type[inner].clsMajorType : &GUID_NULL;
			const GUID *const minor = pin.type[inner].clsMinorType ? pin.type[inner].clsMinorType : &GUID_NULL;
			const DWORD major_at = pool(bytes, start, &end, major, sizeof *major);
			*(data_type *)(bytes + at) = (data_type){{'0' + inner % 10, 't', 'y', '3'}, 0, major_at, pool(bytes, start, &end, minor, sizeof *minor)};
		}
		for (inner = 0; inner < pin.media; ++inner, at += sizeof(DWORD))
			*(DWORD *)(bytes + at) = pool(bytes, start, &end, &pin.medium[inner], sizeof *pin.medium);
		if (pin.category) {
			*(DWORD *)(bytes + at) = pool(bytes, start, &end, pin.category, sizeof *pin.category);
			at += sizeof(DWORD);
		}
	}
	*size = end;
	return S_OK;
}

/* ---- IFilterMapper3 ---- */

typedef struct {
	IFilterMapper3 face;
	LONG references;
} mapper;

static ULONG reference_mapper(mapper *self) { return InterlockedIncrement(&self->references); }

static ULONG release_mapper(mapper *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left)
		LocalFree(self);
	return left;
}

static HRESULT query_mapper(mapper *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IFilterMapper2) || same(iid, &IID_IFilterMapper3) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	reference_mapper(self);
	return S_OK;
}

FACE_OF(mapper, IFilterMapper3, face, query_mapper, reference_mapper, release_mapper)

static HRESULT set_text(HKEY key, const WCHAR *name, const WCHAR *text)
{
	return registry_result(RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)text, (lstrlenW(text) + 1) * sizeof *text));
}

static HRESULT open_key(const WCHAR *path, HKEY *out)
{
	return registry_result(RegCreateKeyExW(HKEY_CLASSES_ROOT, path, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, out, NULL));
}

static HRESULT WINAPI face_category(IFilterMapper3 *self, REFCLSID category, DWORD merit, LPCWSTR name)
{
	WCHAR path[256], text[40];
	HRESULT status;
	HKEY key;
	(void)self;
	StringFromGUID2(category, text, ARRAYSIZE(text));
	key_of(&CLSID_ActiveMovieCategories, text, path);
	if (FAILED(status = open_key(path, &key)))
		return status;
	status = set_text(key, L"FriendlyName", name ? name : L"");
	set_text(key, L"CLSID", text);
	RegSetValueExW(key, L"Merit", 0, REG_DWORD, (const BYTE *)&merit, sizeof merit);
	RegCloseKey(key);
	return status;
}

/* A filter without an instance is known by its class. */
static void instance_key(const CLSID *category, const WCHAR *instance, REFCLSID filter, WCHAR path[256], WCHAR name[160])
{
	if (instance && *instance)
		lstrcpynW(name, instance, 160);
	else
		StringFromGUID2(filter, name, 40);
	key_of(category ? category : &CLSID_LegacyAmFilterCategory, name, path);
}

static HRESULT WINAPI face_unregister(IFilterMapper3 *self, const CLSID *category, LPCOLESTR instance, REFCLSID filter)
{
	WCHAR path[256], name[160];
	(void)self;
	instance_key(category, instance, filter, path, name);
	return registry_result(RegDeleteTreeW(HKEY_CLASSES_ROOT, path));
}

static HRESULT WINAPI face_register(IFilterMapper3 *self, REFCLSID filter, LPCWSTR friendly, IMoniker **moniker, const CLSID *category, LPCOLESTR instance,
	const REGFILTER2 *about)
{
	WCHAR path[256], name[160], text[40];
	HRESULT status;
	BYTE *data;
	DWORD size;
	HKEY key;
	(void)self;
	if (!about || !friendly)
		return E_POINTER;
	if (about->dwVersion != 1 && about->dwVersion != 2)
		return E_INVALIDARG;
	instance_key(category, instance, filter, path, name);
	if (FAILED(status = pack(about, &data, &size)))
		return status;
	if (SUCCEEDED(status = open_key(path, &key))) {
		StringFromGUID2(filter, text, ARRAYSIZE(text));
		if (SUCCEEDED(status = set_text(key, L"FriendlyName", friendly)) && SUCCEEDED(status = set_text(key, L"CLSID", text)))
			status = registry_result(RegSetValueExW(key, L"FilterData", 0, REG_BINARY, data, size));
		RegCloseKey(key);
	}
	LocalFree(data);
	/* A device that was found names itself, and hears nothing back. */
	if (SUCCEEDED(status) && moniker && !*moniker)
		status = make_moniker(category ? category : &CLSID_LegacyAmFilterCategory, name, NULL, moniker);
	return status;
}

static HRESULT WINAPI face_matching(IFilterMapper3 *self, IEnumMoniker **out, DWORD flags, BOOL exact, DWORD merit, BOOL needs_input, DWORD inputs,
	const GUID *input_types, const REGPINMEDIUM *input_medium, const CLSID *input_category, BOOL shows, BOOL needs_output, DWORD outputs,
	const GUID *output_types, const REGPINMEDIUM *output_medium, const CLSID *output_category)
{
	const search wanted = {exact, needs_input, shows, needs_output, merit, inputs, outputs, input_types, output_types};
	IMoniker **found;
	ULONG count;
	HRESULT status;
	(void)self, (void)flags, (void)input_medium, (void)input_category, (void)output_medium, (void)output_category;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (FAILED(status = look_for(&wanted, &found, &count)))
		return status;
	return list_monikers(found, count, out);
}

static HRESULT WINAPI face_devices(IFilterMapper3 *self, ICreateDevEnum **out)
{
	return (void)self, out ? CoCreateInstance(&CLSID_SystemDeviceEnum, NULL, CLSCTX_INPROC_SERVER, &IID_ICreateDevEnum, (void **)out) : E_POINTER;
}

static IFilterMapper3Vtbl face_table = {face_query, face_reference, face_release, face_category, face_unregister, face_register, face_matching, face_devices};

HRESULT make_mapper(REFIID iid, void **out)
{
	mapper *const made = LocalAlloc(LPTR, sizeof *made);
	HRESULT status;
	if (!made)
		return E_OUTOFMEMORY;
	made->face.lpVtbl = &face_table;
	made->references = 1;
	status = query_mapper(made, iid, out);
	release_mapper(made);
	return status;
}
