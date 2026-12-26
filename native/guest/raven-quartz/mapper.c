/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the filter mapper, which registers the filters of installers and finds the ones that take a kind of media. */
#include "devices.h"
#include "filter_data.h"
#include "graph.h"
#include <olectl.h>

/* ---- searching ---- */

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

/* ---- IFilterMapper3 ---- */

static const GUID IID_IAMFilterData = {0x97f7c4d4, 0x547b, 0x4a5f, {0x83, 0x32, 0x53, 0x64, 0x30, 0xad, 0x2e, 0x4d}};

typedef struct {
	IFilterMapper3 face;
	IFilterMapper older;
	IAMFilterData data;
	joint joint;
	/* The description that was read last; the program gets the address of this pointer to it. */
	REGFILTER2 *read;
} mapper;

static HRESULT query_mapper(mapper *self, REFIID iid, void **out) { return query_joint(&self->joint, iid, out); }
static ULONG reference_mapper(mapper *self) { return reference_joint(&self->joint); }
static ULONG release_mapper(mapper *self) { return release_joint(&self->joint); }

static HRESULT find_in_mapper(void *owner, REFIID iid, void **out)
{
	mapper *const mine = owner;
	*out = same(iid, &IID_IFilterMapper2) || same(iid, &IID_IFilterMapper3) ? (void *)&mine->face : same(iid, &IID_IFilterMapper) ? (void *)&mine->older :
		same(iid, &IID_IAMFilterData) ? (void *)&mine->data : NULL;
	return *out ? reference_mapper(mine), S_OK : E_NOINTERFACE;
}

static void destroy_mapper(void *owner) { LocalFree(owner); }

FACE_OF(mapper, IFilterMapper3, face, query_mapper, reference_mapper, release_mapper)
FACE_OF(mapper, IFilterMapper, older, query_mapper, reference_mapper, release_mapper)
FACE_OF(mapper, IAMFilterData, data, query_mapper, reference_mapper, release_mapper)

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
	if (FAILED(status = pack_filter(about, &data, &size)))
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

/* ---- IAMFilterData ---- */

static HRESULT WINAPI data_parse(IAMFilterData *self, BYTE *bytes, ULONG size, BYTE **out)
{
	mapper *const mine = of_data(self);
	if (!bytes || !out)
		return E_POINTER;
	const HRESULT status = unpack_filter(bytes, size, &mine->read);
	*out = SUCCEEDED(status) ? (BYTE *)&mine->read : NULL;
	return status;
}

static HRESULT WINAPI data_create(IAMFilterData *self, REGFILTER2 *filter, BYTE **out, ULONG *size)
{
	BYTE *packed;
	DWORD length;
	(void)self;
	if (!filter || !out || !size)
		return E_POINTER;
	HRESULT status = pack_filter(filter, &packed, &length);
	if (FAILED(status))
		return status;
	if ((*out = CoTaskMemAlloc(length)))
		memcpy(*out, packed, length);
	else
		status = E_OUTOFMEMORY;
	*size = length;
	LocalFree(packed);
	return status;
}

static IAMFilterDataVtbl data_table = {data_query, data_reference, data_release, data_parse, data_create};

/* ---- the filters an older search found ---- */

typedef struct {
	IEnumRegFilters face;
	LONG references;
	IEnumMoniker *found;
} finding;

static ULONG reference_finding(finding *self) { return InterlockedIncrement(&self->references); }

static ULONG release_finding(finding *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		IEnumMoniker_Release(self->found);
		LocalFree(self);
	}
	return left;
}

static HRESULT query_finding(finding *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IEnumRegFilters) ? self : NULL;
	return *out ? reference_finding(self), S_OK : E_NOINTERFACE;
}

static finding *finding_of(IEnumRegFilters *self) { return CONTAINING_RECORD(self, finding, face); }
static HRESULT WINAPI finding_query(IEnumRegFilters *self, REFIID iid, void **out) { return query_finding(finding_of(self), iid, out); }
static ULONG WINAPI finding_reference(IEnumRegFilters *self) { return reference_finding(finding_of(self)); }
static ULONG WINAPI finding_release(IEnumRegFilters *self) { return release_finding(finding_of(self)); }

/* One block with the class and, behind it, the name. */
static REGFILTER *describe(IMoniker *moniker)
{
	VARIANT identity, name;
	REGFILTER *made = NULL;
	if (FAILED(read_value(moniker, L"CLSID", &identity)))
		return NULL;
	if (SUCCEEDED(read_value(moniker, L"FriendlyName", &name))) {
		if (identity.vt == VT_BSTR && name.vt == VT_BSTR && (made = CoTaskMemAlloc(sizeof *made + (SysStringLen(name.bstrVal) + 1) * sizeof(WCHAR)))) {
			made->Name = (WCHAR *)(made + 1);
			memcpy(made->Name, name.bstrVal, (SysStringLen(name.bstrVal) + 1) * sizeof(WCHAR));
			if (FAILED(CLSIDFromString(identity.bstrVal, &made->Clsid)))
				made->Clsid = GUID_NULL;
		}
		VariantClear(&name);
	}
	VariantClear(&identity);
	return made;
}

static HRESULT WINAPI finding_next(IEnumRegFilters *self, ULONG wanted, REGFILTER **out, ULONG *given)
{
	finding *const mine = finding_of(self);
	IMoniker *one;
	ULONG count = 0;
	if (!out)
		return E_POINTER;
	while (count < wanted && IEnumMoniker_Next(mine->found, 1, &one, NULL) == S_OK) {
		if ((out[count] = describe(one)))
			++count;
		IMoniker_Release(one);
	}
	if (given)
		*given = count;
	return count == wanted ? S_OK : S_FALSE;
}

static HRESULT WINAPI finding_skip(IEnumRegFilters *self, ULONG count) { return (void)self, (void)count, E_NOTIMPL; }
static HRESULT WINAPI finding_reset(IEnumRegFilters *self) { return IEnumMoniker_Reset(finding_of(self)->found); }
static HRESULT WINAPI finding_clone(IEnumRegFilters *self, IEnumRegFilters **out) { return (void)self, (void)out, E_NOTIMPL; }
static IEnumRegFiltersVtbl finding_table = {finding_query, finding_reference, finding_release, finding_next, finding_skip, finding_reset, finding_clone};

/* ---- IFilterMapper ---- */

/* The key that the older interface keeps a filter in, or one below it. */
static void class_key(REFCLSID filter, const WCHAR *below, WCHAR out[400])
{
	lstrcpyW(out, L"CLSID\\");
	StringFromGUID2(filter, out + lstrlenW(out), 40);
	if (below) {
		lstrcatW(out, L"\\Pins\\");
		lstrcpynW(out + lstrlenW(out), below, 200);
	}
}

static HRESULT set_number(HKEY key, const WCHAR *name, DWORD value)
{
	return registry_result(RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE *)&value, sizeof value));
}

static HRESULT open_there(const WCHAR *path, HKEY *out)
{
	return RegOpenKeyExW(HKEY_CLASSES_ROOT, path, 0, KEY_READ | KEY_WRITE, out) ? VFW_E_BAD_KEY : S_OK;
}

static HRESULT WINAPI older_register(IFilterMapper *self, CLSID filter, LPCWSTR name, DWORD merit)
{
	WCHAR path[400] = L"Filter\\";
	HRESULT status;
	HKEY key, pins;
	(void)self;
	if (!name)
		return E_POINTER;
	StringFromGUID2(&filter, path + lstrlenW(path), 40);
	if (FAILED(status = open_key(path, &key)))
		return status;
	status = set_text(key, NULL, name);
	RegCloseKey(key);
	class_key(&filter, NULL, path);
	if (FAILED(status) || FAILED(status = open_key(path, &key)))
		return status;
	status = set_number(key, L"Merit", merit);
	if (SUCCEEDED(status) && SUCCEEDED(status = registry_result(RegCreateKeyExW(key, L"Pins", 0, NULL, 0, KEY_WRITE, NULL, &pins, NULL))))
		RegCloseKey(pins);
	RegCloseKey(key);
	return status;
}

static HRESULT WINAPI older_instance(IFilterMapper *self, CLSID filter, LPCWSTR name, CLSID *out) { return (void)self, (void)filter, (void)name, (void)out, E_NOTIMPL; }

static HRESULT WINAPI older_pin(IFilterMapper *self, CLSID filter, LPCWSTR name, BOOL shows, BOOL output, BOOL zero, BOOL many, CLSID leads_to, LPCWSTR leads_to_pin)
{
	WCHAR path[400], text[40];
	HRESULT status;
	HKEY key;
	(void)self;
	if (!name)
		return E_POINTER;
	class_key(&filter, NULL, path);
	if (FAILED(status = open_there(path, &key)))
		return status;
	RegCloseKey(key);
	class_key(&filter, name, path);
	if (FAILED(status = open_key(path, &key)))
		return status;
	set_number(key, L"Direction", !!output);
	set_number(key, L"IsRendered", !!shows);
	set_number(key, L"AllowedZero", !!zero);
	status = set_number(key, L"AllowedMany", !!many);
	if (!same(&leads_to, &GUID_NULL)) {
		StringFromGUID2(&leads_to, text, ARRAYSIZE(text));
		set_text(key, L"ConnectsToFilter", text);
	}
	if (leads_to_pin)
		set_text(key, L"ConnectsToPin", leads_to_pin);
	RegCloseKey(key);
	return status;
}

static HRESULT WINAPI older_type(IFilterMapper *self, CLSID filter, LPCWSTR name, CLSID major, CLSID minor)
{
	WCHAR path[400], type[100] = L"Types\\";
	HRESULT status;
	HKEY key, made;
	(void)self;
	if (!name)
		return E_POINTER;
	class_key(&filter, name, path);
	if (FAILED(status = open_there(path, &key)))
		return status;
	StringFromGUID2(&major, type + lstrlenW(type), 40);
	lstrcatW(type, L"\\");
	StringFromGUID2(&minor, type + lstrlenW(type), 40);
	if (SUCCEEDED(status = registry_result(RegCreateKeyExW(key, type, 0, NULL, 0, KEY_WRITE, NULL, &made, NULL))))
		RegCloseKey(made);
	RegCloseKey(key);
	return status;
}

/* What was never registered is gone as well. */
static HRESULT WINAPI older_unregister(IFilterMapper *self, CLSID filter)
{
	WCHAR path[400] = L"Filter\\";
	HKEY key;
	(void)self;
	StringFromGUID2(&filter, path + lstrlenW(path), 40);
	RegDeleteTreeW(HKEY_CLASSES_ROOT, path);
	class_key(&filter, NULL, path);
	if (!RegOpenKeyExW(HKEY_CLASSES_ROOT, path, 0, KEY_READ | KEY_WRITE, &key)) {
		RegDeleteValueW(key, L"Merit");
		RegDeleteTreeW(key, L"Pins");
		RegCloseKey(key);
	}
	return S_OK;
}

static HRESULT WINAPI older_unregister_instance(IFilterMapper *self, CLSID instance) { return (void)self, (void)instance, E_NOTIMPL; }

static HRESULT WINAPI older_unregister_pin(IFilterMapper *self, CLSID filter, LPCWSTR name)
{
	WCHAR path[400];
	(void)self;
	if (!name)
		return E_POINTER;
	class_key(&filter, name, path);
	RegDeleteTreeW(HKEY_CLASSES_ROOT, path);
	return S_OK;
}

static HRESULT WINAPI older_matching(IFilterMapper *self, IEnumRegFilters **out, DWORD merit, BOOL needs_input, CLSID input_major, CLSID input_minor, BOOL shows,
	BOOL needs_output, CLSID output_major, CLSID output_minor)
{
	const GUID input[] = {input_major, input_minor}, output[] = {output_major, output_minor};
	const search wanted = {FALSE, needs_input, shows, needs_output, merit, 1, 1, input, output};
	finding *made;
	IMoniker **found;
	ULONG count;
	HRESULT status;
	(void)self;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(made = LocalAlloc(LPTR, sizeof *made)))
		return E_OUTOFMEMORY;
	if (FAILED(status = look_for(&wanted, &found, &count)) || FAILED(status = list_monikers(found, count, &made->found))) {
		LocalFree(made);
		return status;
	}
	made->face.lpVtbl = &finding_table;
	made->references = 1;
	*out = &made->face;
	return S_OK;
}

static IFilterMapperVtbl older_table = {older_query, older_reference, older_release, older_register, older_instance, older_pin, older_type, older_unregister,
	older_unregister_instance, older_unregister_pin, older_matching};

HRESULT make_mapper(IUnknown *outer, REFIID iid, void **out)
{
	mapper *const made = LocalAlloc(LPTR, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	made->face.lpVtbl = &face_table;
	made->older.lpVtbl = &older_table;
	made->data.lpVtbl = &data_table;
	open_joint(&made->joint, made, outer, find_in_mapper, destroy_mapper);
	return hand_out(&made->joint, iid, out);
}
