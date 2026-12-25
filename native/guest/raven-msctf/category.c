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
