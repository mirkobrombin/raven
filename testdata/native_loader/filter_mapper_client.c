/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The older interface that filters are registered and searched with, piece by piece: what it writes to the registry, and which searches find it. */
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <cguid.h>
#include <dshow.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "filter_mapper_answers.inc"
#endif

DEFINE_GUID(filter_data, 0x97f7c4d4, 0x547b, 0x4a5f, 0x83, 0x32, 0x53, 0x64, 0x30, 0xad, 0x2e, 0x4d);
DEFINE_GUID(own_filter, 0x0b1f1c51, 0x7d9e, 0x4f0b, 0x8e, 0x55, 0x31, 0x5d, 0x02, 0x6a, 0x77, 0x01);
DEFINE_GUID(other_filter, 0x0b1f1c51, 0x7d9e, 0x4f0b, 0x8e, 0x55, 0x31, 0x5d, 0x02, 0x6a, 0x77, 0x02);
DEFINE_GUID(own_instance, 0x0b1f1c51, 0x7d9e, 0x4f0b, 0x8e, 0x55, 0x31, 0x5d, 0x02, 0x6a, 0x77, 0x03);
DEFINE_GUID(own_major, 0x0b1f1c51, 0x7d9e, 0x4f0b, 0x8e, 0x55, 0x31, 0x5d, 0x02, 0x6a, 0x77, 0x04);
DEFINE_GUID(own_minor, 0x0b1f1c51, 0x7d9e, 0x4f0b, 0x8e, 0x55, 0x31, 0x5d, 0x02, 0x6a, 0x77, 0x05);
DEFINE_GUID(other_minor, 0x0b1f1c51, 0x7d9e, 0x4f0b, 0x8e, 0x55, 0x31, 0x5d, 0x02, 0x6a, 0x77, 0x06);

static void tell_key(const WCHAR *path, int depth)
{
	HKEY key;
	const LONG status = RegOpenKeyExW(HKEY_CLASSES_ROOT, path, 0, KEY_READ, &key);
	note("  key \"%S\"", path);
	if (status) {
		note(" %d\n", (int)status);
		return;
	}
	/* By their names: the order they are kept in is the registry's matter. */
	WCHAR names[16][128];
	DWORD count = 0;
	for (DWORD length = ARRAYSIZE(names[0]); count < ARRAYSIZE(names) && !RegEnumValueW(key, count, names[count], &length, NULL, NULL, NULL, NULL);
		length = ARRAYSIZE(names[0]))
		++count;
	for (DWORD at = 0; at < count; ++at) {
		WCHAR name[128];
		BYTE bytes[256];
		DWORD size = sizeof bytes, type, first = at;
		for (DWORD other = at + 1; other < count; ++other)
			if (lstrcmpiW(names[other], names[first]) < 0)
				first = other;
		lstrcpyW(name, names[first]);
		lstrcpyW(names[first], names[at]);
		if (RegQueryValueExW(key, name, NULL, &type, bytes, &size))
			break;
		note(" %S=%d", name, (int)type);
		if (type == REG_SZ)
			note(":%S", (WCHAR *)bytes);
		else
			for (DWORD byte = 0; byte < size; ++byte)
				note("%c%02x", byte ? ' ' : ':', bytes[byte]);
	}
	note("\n");
	for (DWORD at = 0;; ++at) {
		WCHAR name[128], inner[400];
		DWORD length = ARRAYSIZE(name);
		if (RegEnumKeyExW(key, at, name, &length, NULL, NULL, NULL, NULL))
			break;
		wsprintfW(inner, L"%s\\%s", path, name);
		if (depth < 6)
			tell_key(inner, depth + 1);
	}
	RegCloseKey(key);
}

static void tell_registry(void)
{
	static const WCHAR *const places[] = {L"Filter", L"CLSID", L"CLSID\\{083863F1-70DE-11D0-BD40-00A0C911CE86}\\Instance"};
	static const GUID *const ids[] = {&own_filter, &other_filter, &own_instance};
	for (int place = 0; place < ARRAYSIZE(places); ++place)
		for (int id = 0; id < ARRAYSIZE(ids); ++id) {
			WCHAR path[200], text[40];
			StringFromGUID2(ids[id], text, ARRAYSIZE(text));
			wsprintfW(path, L"%s\\%s", places[place], text);
			tell_key(path, 0);
		}
}

static void search(IFilterMapper *mapper, const char *name, DWORD merit, BOOL needs_input, const GUID *major, const GUID *minor, BOOL shows, BOOL needs_output,
	const GUID *out_major, const GUID *out_minor)
{
	IEnumRegFilters *list = NULL;
	REGFILTER *one;
	ULONG given;
	const HRESULT status = IFilterMapper_EnumMatchingFilters(mapper, &list, merit, needs_input, *major, *minor, shows, needs_output, *out_major, *out_minor);
	note(" %s %x", name, (UINT)status);
	if (SUCCEEDED(status) && list) {
		while (IEnumRegFilters_Next(list, 1, &one, &given) == S_OK) {
			if (!memcmp(&one->Clsid, &own_filter, 15))
				note(" %d \"%S\"", one->Clsid.Data4[7], one->Name);
			CoTaskMemFree(one);
		}
		IEnumRegFilters *copy = (void *)7;
		const HRESULT copied = IEnumRegFilters_Clone(list, &copy);
		note(" copy %x", (UINT)copied);
		if (SUCCEEDED(copied) && copy)
			IEnumRegFilters_Release(copy);
		note(" skip %x", (UINT)IEnumRegFilters_Skip(list, 1));
		note(" reset %x", (UINT)IEnumRegFilters_Reset(list));
		note(" next %x", (UINT)IEnumRegFilters_Next(list, 0, &one, &given));
		IEnumRegFilters_Release(list);
	}
	note("\n");
}

static void searches(IFilterMapper *mapper)
{
	search(mapper, "any", 0, FALSE, &GUID_NULL, &GUID_NULL, FALSE, FALSE, &GUID_NULL, &GUID_NULL);
	search(mapper, "liked", MERIT_NORMAL + 1, FALSE, &GUID_NULL, &GUID_NULL, FALSE, FALSE, &GUID_NULL, &GUID_NULL);
	search(mapper, "input", 0, TRUE, &GUID_NULL, &GUID_NULL, FALSE, FALSE, &GUID_NULL, &GUID_NULL);
	search(mapper, "own input", 0, TRUE, &own_major, &GUID_NULL, FALSE, FALSE, &GUID_NULL, &GUID_NULL);
	search(mapper, "own minor", 0, TRUE, &own_major, &own_minor, FALSE, FALSE, &GUID_NULL, &GUID_NULL);
	search(mapper, "other minor", 0, TRUE, &own_major, &other_minor, FALSE, FALSE, &GUID_NULL, &GUID_NULL);
	search(mapper, "not needed", 0, FALSE, &own_major, &other_minor, FALSE, FALSE, &GUID_NULL, &GUID_NULL);
	search(mapper, "shows", 0, TRUE, &own_major, &own_minor, TRUE, FALSE, &GUID_NULL, &GUID_NULL);
	search(mapper, "output", 0, TRUE, &own_major, &own_minor, FALSE, TRUE, &GUID_NULL, &GUID_NULL);
	search(mapper, "own output", 0, TRUE, &own_major, &own_minor, FALSE, TRUE, &own_major, &own_minor);
	search(mapper, "other output", 0, TRUE, &own_major, &own_minor, FALSE, TRUE, &own_major, &other_minor);
}

static void tell_property(IPropertyBag *bag, const WCHAR *name)
{
	VARIANT value;
	VariantInit(&value);
	const HRESULT status = IPropertyBag_Read(bag, name, &value, NULL);
	note(" %S %x %d", name, (UINT)status, value.vt);
	if (SUCCEEDED(status) && value.vt == VT_BSTR)
		note(" \"%S\"", value.bstrVal);
	else if (SUCCEEDED(status) && value.vt == (VT_ARRAY | VT_UI1)) {
		BYTE *bytes;
		LONG last = -1;
		SafeArrayGetUBound(value.parray, 1, &last);
		SafeArrayAccessData(value.parray, (void **)&bytes);
		for (LONG at = 0; at <= last; ++at)
			note("%c%02x", at ? ' ' : ':', bytes[at]);
		SafeArrayUnaccessData(value.parray);
	}
	VariantClear(&value);
}

/* The same filters as objects that name them, which the newer interfaces give. */
static void tell_names(IEnumMoniker *list)
{
	IMoniker *one;
	while (IEnumMoniker_Next(list, 1, &one, NULL) == S_OK) {
		WCHAR *name = NULL;
		IPropertyBag *bag = NULL;
		if (SUCCEEDED(IMoniker_GetDisplayName(one, NULL, NULL, &name)) && name) {
			WCHAR *found = name;
			while (*found && CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, found, 9, L"{0B1F1C51", 9) != CSTR_EQUAL)
				++found;
			if (*found && SUCCEEDED(IMoniker_BindToStorage(one, NULL, NULL, &IID_IPropertyBag, (void **)&bag))) {
				note("  name \"%S\"", name);
				tell_property(bag, L"FriendlyName");
				tell_property(bag, L"CLSID");
				tell_property(bag, L"FilterData");
				tell_property(bag, L"Merit");
				note("\n");
				IPropertyBag_Release(bag);
			}
			CoTaskMemFree(name);
		}
		IMoniker_Release(one);
	}
}

static void newer_searches(void)
{
	IFilterMapper2 *mapper = NULL;
	ICreateDevEnum *devices = NULL;
	IEnumMoniker *list = NULL;
	CoCreateInstance(&CLSID_FilterMapper2, NULL, CLSCTX_INPROC_SERVER, &IID_IFilterMapper2, (void **)&mapper);
	HRESULT status = IFilterMapper2_EnumMatchingFilters(mapper, &list, 0, TRUE, 0, TRUE, 0, NULL, NULL, NULL, FALSE, FALSE, 0, NULL, NULL, NULL);
	note(" newer %x\n", (UINT)status);
	if (status == S_OK) {
		tell_names(list);
		IEnumMoniker_Release(list);
	}
	IFilterMapper2_Release(mapper);
	status = CoCreateInstance(&CLSID_SystemDeviceEnum, NULL, CLSCTX_INPROC_SERVER, &IID_ICreateDevEnum, (void **)&devices);
	status = ICreateDevEnum_CreateClassEnumerator(devices, &CLSID_LegacyAmFilterCategory, &list, 0);
	note(" devices %x\n", (UINT)status);
	if (status == S_OK) {
		tell_names(list);
		IEnumMoniker_Release(list);
	}
	ICreateDevEnum_Release(devices);
}

static IFilterMapper *anew(IFilterMapper *old)
{
	IFilterMapper *made = NULL;
	IFilterMapper_Release(old);
	CoCreateInstance(&CLSID_FilterMapper, NULL, CLSCTX_INPROC_SERVER, &IID_IFilterMapper, (void **)&made);
	return made;
}

static void make_class(const GUID *id, const WCHAR *name)
{
	WCHAR path[80], text[40];
	HKEY key;
	StringFromGUID2(id, text, ARRAYSIZE(text));
	wsprintfW(path, L"CLSID\\%s", text);
	RegCreateKeyExW(HKEY_CLASSES_ROOT, path, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL);
	if (name)
		RegSetValueExW(key, NULL, 0, REG_SZ, (const BYTE *)name, (lstrlenW(name) + 1) * 2);
	RegCloseKey(key);
}

static void drop_class(const GUID *id)
{
	WCHAR path[80], text[40];
	StringFromGUID2(id, text, ARRAYSIZE(text));
	wsprintfW(path, L"CLSID\\%s", text);
	RegDeleteTreeW(HKEY_CLASSES_ROOT, path);
	wsprintfW(path, L"Filter\\%s", text);
	RegDeleteTreeW(HKEY_CLASSES_ROOT, path);
}

static void faces(const GUID *class, const char *name)
{
	static const struct {
		const char *name;
		const GUID *id;
	} known[] = {{"1", &IID_IFilterMapper}, {"2", &IID_IFilterMapper2}, {"3", &IID_IFilterMapper3}, {"data", &filter_data}};
	IUnknown *object = NULL, *found;
	const HRESULT status = CoCreateInstance(class, NULL, CLSCTX_INPROC_SERVER, &IID_IUnknown, (void **)&object);
	note("%s %x has", name, (UINT)status);
	if (FAILED(status)) {
		note("\n");
		return;
	}
	for (int at = 0; at < ARRAYSIZE(known); ++at)
		if (SUCCEEDED(IUnknown_QueryInterface(object, known[at].id, (void **)&found))) {
			note(" %s", known[at].name);
			IUnknown_Release(found);
		}
	note("\n");
	IUnknown_Release(object);
}

void raven_entry(void)
{
	static WCHAR first[] = L"First", second[] = L"Second", third[] = L"Third", film[] = L"Own film", other[] = L"Other", kind[] = L"Kind", missing[] = L"Missing";
	IFilterMapper *mapper = NULL;
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	faces(&CLSID_FilterMapper, "older");
	faces(&CLSID_FilterMapper2, "newer");
	drop_class(&own_filter);
	drop_class(&other_filter);
	drop_class(&own_instance);
	HRESULT status = CoCreateInstance(&CLSID_FilterMapper, NULL, CLSCTX_INPROC_SERVER, &IID_IFilterMapper, (void **)&mapper);
	note("mapper %x\n", (UINT)status);
	note("pin without a class %x\n", (UINT)IFilterMapper_RegisterPin(mapper, own_filter, first, FALSE, FALSE, FALSE, FALSE, GUID_NULL, NULL));
	note("filter without a class %x\n", (UINT)IFilterMapper_RegisterFilter(mapper, other_filter, other, MERIT_NORMAL));
	tell_registry();
	make_class(&own_filter, L"Class name");
	note("filter %x\n", (UINT)IFilterMapper_RegisterFilter(mapper, own_filter, film, MERIT_NORMAL));
	note("pins %x", (UINT)IFilterMapper_RegisterPin(mapper, own_filter, first, FALSE, FALSE, FALSE, TRUE, GUID_NULL, NULL));
	note(" %x", (UINT)IFilterMapper_RegisterPin(mapper, own_filter, second, TRUE, FALSE, TRUE, FALSE, other_filter, film));
	note(" %x", (UINT)IFilterMapper_RegisterPin(mapper, own_filter, third, FALSE, TRUE, FALSE, FALSE, GUID_NULL, first));
	note(" without a name %x\n", (UINT)IFilterMapper_RegisterPin(mapper, own_filter, NULL, FALSE, TRUE, FALSE, FALSE, GUID_NULL, NULL));
	note("types %x", (UINT)IFilterMapper_RegisterPinType(mapper, own_filter, first, own_major, own_minor));
	note(" %x", (UINT)IFilterMapper_RegisterPinType(mapper, own_filter, first, own_major, own_minor));
	note(" %x", (UINT)IFilterMapper_RegisterPinType(mapper, own_filter, second, own_major, GUID_NULL));
	note(" %x", (UINT)IFilterMapper_RegisterPinType(mapper, own_filter, third, own_major, own_minor));
	note(" on no pin %x", (UINT)IFilterMapper_RegisterPinType(mapper, own_filter, missing, own_major, own_minor));
	note(" without a name %x\n", (UINT)IFilterMapper_RegisterPinType(mapper, own_filter, NULL, own_major, own_minor));
	tell_registry();
	mapper = anew(mapper);
	searches(mapper);
	newer_searches();
	note("instance %x\n", (UINT)IFilterMapper_RegisterFilterInstance(mapper, own_filter, kind, (CLSID *)&own_instance));
	note("no name %x\n", (UINT)IFilterMapper_RegisterFilter(mapper, own_filter, NULL, MERIT_NORMAL));
	note("again %x\n", (UINT)IFilterMapper_RegisterFilter(mapper, own_filter, other, MERIT_PREFERRED));
	mapper = anew(mapper);
	search(mapper, "liked", MERIT_NORMAL + 1, FALSE, &GUID_NULL, &GUID_NULL, FALSE, FALSE, &GUID_NULL, &GUID_NULL);
	note("away pin %x", (UINT)IFilterMapper_UnregisterPin(mapper, own_filter, second));
	note(" %x", (UINT)IFilterMapper_UnregisterPin(mapper, own_filter, second));
	note(" %x\n", (UINT)IFilterMapper_UnregisterPin(mapper, own_filter, NULL));
	note("away instance %x\n", (UINT)IFilterMapper_UnregisterFilterInstance(mapper, own_instance));
	note("away filter %x", (UINT)IFilterMapper_UnregisterFilter(mapper, own_filter));
	note(" %x", (UINT)IFilterMapper_UnregisterFilter(mapper, own_filter));
	note(" %x\n", (UINT)IFilterMapper_UnregisterFilter(mapper, other_filter));
	tell_registry();
	search(mapper, "any", 0, FALSE, &GUID_NULL, &GUID_NULL, FALSE, FALSE, &GUID_NULL, &GUID_NULL);
	note("nowhere to %x\n", (UINT)IFilterMapper_EnumMatchingFilters(mapper, NULL, 0, FALSE, GUID_NULL, GUID_NULL, FALSE, FALSE, GUID_NULL, GUID_NULL));
	IFilterMapper_Release(mapper);
	drop_class(&own_filter);
	drop_class(&other_filter);
	drop_class(&own_instance);
	CoUninitialize();
	measured_end();
}
