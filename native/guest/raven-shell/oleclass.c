/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: what the registry says of a class that is embedded in documents: its names, its verbs, the formats of its data,
 * the class that takes its place, and the class of a file. */
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <ole2.h>

#include "classes.h"

HRESULT raven_enum_formats(const FORMATETC *formats, ULONG count, IEnumFORMATETC **out);

HRESULT raven_task_text(const WCHAR *text, LPOLESTR *out)
{
	const SIZE_T size = (lstrlenW(text) + 1) * sizeof(WCHAR);
	*out = CoTaskMemAlloc(size);
	if (!*out)
		return E_OUTOFMEMORY;
	CopyMemory(*out, text, size);
	return S_OK;
}

static BOOL key_exists(HKEY root, const WCHAR *key)
{
	HKEY handle;
	if (RegOpenKeyExW(root, key, 0, KEY_READ, &handle))
		return FALSE;
	RegCloseKey(handle);
	return TRUE;
}

static BOOL class_exists(REFCLSID clsid)
{
	WCHAR key[MAX_PATH];
	raven_class_key(clsid, L"", key);
	return key_exists(HKEY_CLASSES_ROOT, key);
}

/* A number in decimal, with a sign, and where it ends. */
static LONG number_at(const WCHAR **text)
{
	const WCHAR *at = *text;
	LONG value = 0;
	while (*at == ' ')
		++at;
	const BOOL negative = *at == '-';
	for (at += negative; *at >= '0' && *at <= '9'; ++at)
		value = value * 10 + (*at - '0');
	*text = at;
	return negative ? -value : value;
}

/* The next part of a list separated by commas, which ends there; the empty text after the last one. */
static WCHAR *next_part(WCHAR **list)
{
	WCHAR *part = *list, *at = part;
	while (*at && *at != ',')
		++at;
	if (*at)
		*at++ = 0;
	*list = at;
	return part;
}

HRESULT WINAPI ProgIDFromCLSID(REFCLSID clsid, LPOLESTR *identifier)
{
	WCHAR key[MAX_PATH], text[MAX_PATH];
	if (!clsid || !identifier)
		return E_INVALIDARG;
	*identifier = NULL;
	raven_class_key(clsid, L"\\ProgID", key);
	return raven_class_value(key, NULL, text, MAX_PATH) ? raven_task_text(text, identifier) : REGDB_E_CLASSNOTREG;
}

/* The identifier of a class no program has installed yet leads nowhere: there is no directory to install it from. */
HRESULT WINAPI CLSIDFromProgIDEx(LPCOLESTR identifier, LPCLSID clsid)
{
	return CLSIDFromProgID(identifier, clsid);
}

HRESULT WINAPI OleRegGetUserType(REFCLSID clsid, DWORD form, LPOLESTR *type)
{
	WCHAR key[MAX_PATH], text[MAX_PATH];
	if (!clsid || !type || form < USERCLASSTYPE_FULL || form > USERCLASSTYPE_APPNAME)
		return E_INVALIDARG;
	*type = NULL;
	if (!class_exists(clsid))
		return REGDB_E_CLASSNOTREG;
	/* The short name and the program's are beside the full one, which stands for those a class lacks. */
	raven_class_key(clsid, form == USERCLASSTYPE_SHORT ? L"\\AuxUserType\\2" : L"\\AuxUserType\\3", key);
	if (form != USERCLASSTYPE_FULL && raven_class_value(key, NULL, text, MAX_PATH))
		return raven_task_text(text, type);
	raven_class_key(clsid, L"", key);
	return raven_class_value(key, NULL, text, MAX_PATH) ? raven_task_text(text, type) : REGDB_E_READREGDB;
}
