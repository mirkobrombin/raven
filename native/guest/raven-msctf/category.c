/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Which categories the text services belong to, what their identifiers mean and the short numbers that stand for identifiers. */
#include "msctf.h"

static const WCHAR services_key[] = L"SOFTWARE\\Microsoft\\CTF\\TIP";

void guid_text(REFGUID guid, WCHAR out[39]) { StringFromGUID2(guid, out, 39); }

/* Joins the parts, which are known to fit. */
static void join(WCHAR *to, UINT room, const WCHAR *const *parts, UINT count)
{
	UINT at = 0;
	for (UINT index = 0; index < count; ++index) {
		if (index && at + 1 < room)
			to[at++] = '\\';
		for (const WCHAR *from = parts[index]; *from && at + 1 < room; ++from)
			to[at++] = *from;
	}
	to[at] = 0;
}

LSTATUS open_service(REFCLSID class, const WCHAR *below, BOOL create, HKEY *out)
{
	WCHAR name[39], path[320];
	guid_text(class, name);
	const WCHAR *const parts[] = {services_key, name, below};
	join(path, COUNT(path), parts, below ? 3 : 2);
	*out = NULL;
	return create ? RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, out, NULL) :
		RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, out);
}

/* The next key below this one whose name is an identifier. */
BOOL next_guid(HKEY key, DWORD *index, GUID *out)
{
	WCHAR name[64];
	for (;;) {
		DWORD length = COUNT(name);
		const LSTATUS status = RegEnumKeyExW(key, (*index)++, name, &length, NULL, NULL, NULL, NULL);
		if (status == ERROR_SUCCESS && CLSIDFromString(name, out) == S_OK)
			return TRUE;
		if (status != ERROR_SUCCESS && status != ERROR_MORE_DATA)
			return FALSE;
	}
}

static HRESULT open_services(HKEY *out)
{
	return HRESULT_FROM_WIN32(RegOpenKeyExW(HKEY_LOCAL_MACHINE, services_key, 0, KEY_READ, out));
}

/* ---- identifiers and their numbers ---- */

static GUID *known;
static ULONG known_count, known_room;
static SRWLOCK lock = SRWLOCK_INIT;

static HRESULT WINAPI category_atom(ITfCategoryMgr *iface, REFGUID guid, TfGuidAtom *out)
{
	HRESULT result = S_OK;
	if (!guid || !out)
		return E_INVALIDARG;
	*out = TF_INVALID_GUIDATOM;
	AcquireSRWLockExclusive(&lock);
	ULONG index = 0;
	while (index < known_count && !IsEqualGUID(&known[index], guid))
		++index;
	if (index == known_count) {
		GUID *const place = grow((void **)&known, &known_count, &known_room, sizeof *known);
		if (place)
			*place = *guid;
		else
			result = E_OUTOFMEMORY;
	}
	ReleaseSRWLockExclusive(&lock);
	if (SUCCEEDED(result))
		*out = index + 1;
	return result;
}

static HRESULT WINAPI category_guid(ITfCategoryMgr *iface, TfGuidAtom atom, GUID *out)
{
	if (!out)
		return E_INVALIDARG;
	AcquireSRWLockShared(&lock);
	const BOOL found = atom && atom <= known_count;
	*out = found ? known[atom - 1] : (GUID){0};
	ReleaseSRWLockShared(&lock);
	return found ? S_OK : E_FAIL;
}

static HRESULT WINAPI category_same(ITfCategoryMgr *iface, TfGuidAtom atom, REFGUID guid, BOOL *out)
{
	GUID meant;
	if (!guid || !out)
		return E_INVALIDARG;
	category_guid(iface, atom, &meant);
	*out = atom && IsEqualGUID(&meant, guid);
	return S_OK;
}

/* ---- categories ---- */

/* Every item stands below its category and every category below its item. */
static void item_path(const WCHAR *kind, REFGUID outer, REFGUID inner, WCHAR *out, UINT room)
{
	WCHAR first[39], second[39];
	guid_text(outer, first);
	if (inner)
		guid_text(inner, second);
	const WCHAR *const parts[] = {L"Category", kind, first, second};
	join(out, room, parts, inner ? 4 : 3);
}

static HRESULT WINAPI category_register(ITfCategoryMgr *iface, REFCLSID class, REFGUID category, REFGUID item)
{
	WCHAR path[160];
	HKEY key;
	if (!class || !category || !item)
		return E_INVALIDARG;
	for (UINT side = 0; side < 2; ++side) {
		item_path(side ? L"Item" : L"Category", side ? item : category, side ? category : item, path, COUNT(path));
		if (open_service(class, path, TRUE, &key) != ERROR_SUCCESS)
			return E_FAIL;
		RegCloseKey(key);
	}
	return S_OK;
}

static HRESULT WINAPI category_unregister(ITfCategoryMgr *iface, REFCLSID class, REFGUID category, REFGUID item)
{
	WCHAR path[160];
	HKEY key;
	if (!class || !category || !item)
		return E_INVALIDARG;
	if (open_service(class, NULL, TRUE, &key) != ERROR_SUCCESS)
		return E_FAIL;
	for (UINT side = 0; side < 2; ++side) {
		item_path(side ? L"Item" : L"Category", side ? item : category, side ? category : item, path, COUNT(path));
		RegDeleteTreeW(key, path);
	}
	RegCloseKey(key);
	return S_OK;
}

/* What every text service has below that identifier, each once. */
static HRESULT collect(const WCHAR *kind, REFGUID outer, IEnumGUID **out)
{
	WCHAR path[160];
	GUID class, inner, *all = NULL;
	ULONG count = 0, room = 0;
	HKEY services, key;
	if (!outer || !out)
		return E_INVALIDARG;
	item_path(kind, outer, NULL, path, COUNT(path));
	if (SUCCEEDED(open_services(&services))) {
		for (DWORD at = 0; next_guid(services, &at, &class);) {
			if (open_service(&class, path, FALSE, &key) != ERROR_SUCCESS)
				continue;
			for (DWORD place = 0; next_guid(key, &place, &inner);) {
				ULONG index = 0;
				while (index < count && !IsEqualGUID(&all[index], &inner))
					++index;
				GUID *const added = index == count ? grow((void **)&all, &count, &room, sizeof *all) : NULL;
				if (added)
					*added = inner;
			}
			RegCloseKey(key);
		}
		RegCloseKey(services);
	}
	const HRESULT result = create_list(LIST_GUIDS, all, count, (void **)out);
	FREE(all);
	return result;
}

static HRESULT WINAPI category_of_item(ITfCategoryMgr *iface, REFGUID item, IEnumGUID **out) { return collect(L"Item", item, out); }
static HRESULT WINAPI category_items(ITfCategoryMgr *iface, REFGUID category, IEnumGUID **out) { return collect(L"Category", category, out); }

static HRESULT WINAPI category_closest(ITfCategoryMgr *iface, REFGUID item, GUID *out, const GUID **wanted, ULONG count)
{
	IEnumGUID *all;
	GUID one;
	if (!item || !out || (count && !wanted))
		return E_INVALIDARG;
	*out = (GUID){0};
	HRESULT result = collect(L"Item", item, &all);
	if (FAILED(result))
		return result;
	result = S_FALSE;
	while (result == S_FALSE && CALL(all, Next, 1, &one, NULL) == S_OK)
		for (ULONG index = 0; index < max(count, 1) && result == S_FALSE; ++index)
			if (!count || IsEqualGUID(wanted[index], &one)) {
				*out = one;
				result = S_OK;
			}
	CALL(all, Release);
	return result;
}

/* ---- what an identifier says ---- */

static LSTATUS open_meaning(REFCLSID class, REFGUID guid, BOOL create, HKEY *out)
{
	WCHAR name[39], path[64];
	guid_text(guid, name);
	const WCHAR *const parts[] = {L"Description", name};
	join(path, COUNT(path), parts, 2);
	return open_service(class, path, create, out);
}

static HRESULT set_meaning(REFCLSID class, REFGUID guid, const WCHAR *value, DWORD type, const void *data, DWORD size)
{
	HKEY key;
	if (!class || !guid || (!data && size))
		return E_INVALIDARG;
	if (open_meaning(class, guid, TRUE, &key) != ERROR_SUCCESS)
		return E_FAIL;
	const LSTATUS status = RegSetValueExW(key, value, 0, type, data, size);
	RegCloseKey(key);
	return status == ERROR_SUCCESS ? S_OK : E_FAIL;
}

static HRESULT drop_meaning(REFCLSID class, REFGUID guid, const WCHAR *value)
{
	HKEY key;
	if (!class || !guid)
		return E_INVALIDARG;
	if (open_meaning(class, guid, TRUE, &key) != ERROR_SUCCESS)
		return E_FAIL;
	RegDeleteValueW(key, value);
	RegCloseKey(key);
	return S_OK;
}

/* Asks every text service for the value; the text, if that is what is wanted, is the caller's to free. */
static BOOL get_meaning(REFGUID guid, const WCHAR *value, DWORD wanted, void **out, DWORD *size)
{
	GUID class;
	HKEY services, key;
	BOOL found = FALSE;
	if (FAILED(open_services(&services)))
		return FALSE;
	for (DWORD at = 0; !found && next_guid(services, &at, &class);) {
		DWORD type;
		if (open_meaning(&class, guid, FALSE, &key) != ERROR_SUCCESS)
			continue;
		if (RegQueryValueExW(key, value, NULL, &type, NULL, size) == ERROR_SUCCESS && type == wanted) {
			*out = ALLOC(*size + sizeof (WCHAR));
			found = *out && RegQueryValueExW(key, value, NULL, &type, *out, size) == ERROR_SUCCESS;
			if (!found)
				FREE(*out);
		}
		RegCloseKey(key);
	}
	RegCloseKey(services);
	return found;
}

static HRESULT WINAPI category_describe(ITfCategoryMgr *iface, REFCLSID class, REFGUID guid, const WCHAR *text, ULONG length)
{
	WCHAR *const copy = ALLOC((length + 1) * sizeof *copy);
	if (!copy)
		return E_OUTOFMEMORY;
	if (text)
		CopyMemory(copy, text, length * sizeof *copy);
	const HRESULT result = set_meaning(class, guid, L"Description", REG_SZ, copy, (length + 1) * sizeof *copy);
	FREE(copy);
	return result;
}

static HRESULT WINAPI category_undescribe(ITfCategoryMgr *iface, REFCLSID class, REFGUID guid) { return drop_meaning(class, guid, L"Description"); }

static HRESULT WINAPI category_description(ITfCategoryMgr *iface, REFGUID guid, BSTR *out)
{
	void *text;
	DWORD size = 0;
	if (!guid || !out)
		return E_INVALIDARG;
	*out = NULL;
	if (!get_meaning(guid, L"Description", REG_SZ, &text, &size))
		return E_FAIL;
	*out = SysAllocString(text);
	FREE(text);
	return *out ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI category_set_number(ITfCategoryMgr *iface, REFCLSID class, REFGUID guid, DWORD number)
{
	return set_meaning(class, guid, L"DWORD", REG_DWORD, &number, sizeof number);
}

static HRESULT WINAPI category_drop_number(ITfCategoryMgr *iface, REFCLSID class, REFGUID guid) { return drop_meaning(class, guid, L"DWORD"); }

static HRESULT WINAPI category_number(ITfCategoryMgr *iface, REFGUID guid, DWORD *out)
{
	void *data;
	DWORD size = 0;
	if (!guid || !out)
		return E_INVALIDARG;
	*out = 0;
	if (!get_meaning(guid, L"DWORD", REG_DWORD, &data, &size))
		return E_FAIL;
	if (size == sizeof *out)
		CopyMemory(out, data, sizeof *out);
	FREE(data);
	return S_OK;
}

/* ---- the object, which has no state ---- */

static HRESULT WINAPI category_query(ITfCategoryMgr *iface, REFIID riid, void **out)
{
	static const interface_place places[] = {{&IID_IUnknown, 0}, {&IID_ITfCategoryMgr, 0}};
	return find_interface(iface, places, COUNT(places), riid, out);
}

static ULONG WINAPI category_add(ITfCategoryMgr *iface) { return InterlockedIncrement(&objects) + 1; }
static ULONG WINAPI category_release(ITfCategoryMgr *iface) { return InterlockedDecrement(&objects); }

HRESULT create_categories(IUnknown *outer, REFIID riid, void **out)
{
	static ITfCategoryMgrVtbl methods = {category_query, category_add, category_release, category_register, category_unregister, category_of_item,
		category_items, category_closest, category_describe, category_undescribe, category_description, category_set_number, category_drop_number,
		category_number, category_atom, category_guid, category_same};
	static ITfCategoryMgr own = {&methods};
	return outer ? CLASS_E_NOAGGREGATION : category_query(&own, riid, out);
}
