/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#define CRYPT_OID_INFO_HAS_EXTRA_FIELDS
#include "crypt_private.h"

/* What object identifiers mean: those the system knows, which the host keeps, and those programs registered, which are read once, when the
 * first one is looked for. */

#define INFO_KEY L"Software\\Microsoft\\Cryptography\\OID\\EncodingType 0\\CryptDllFindOIDInfo"
/* The identifier and its group make the name of a key: 1.2.3!7. */
#define NAME_ROOM 256

__declspec(dllimport) const CRYPT_OID_INFO *WINAPI RavenIdentifiers(DWORD *count);

struct registered {
	struct registered *next;
	BOOL before;
	CRYPT_OID_INFO info;
	char oid[NAME_ROOM];
};

static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
static struct registered *registered;

static BOOL fail(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

static void *info_value(HKEY key, LPCWSTR name, DWORD wanted, DWORD *size)
{
	DWORD kind;
	void *data;

	*size = 0;
	if (RegQueryValueExW(key, name, NULL, &kind, NULL, size) || kind != wanted || !(data = crypt_allocate(*size + sizeof(WCHAR))))
		return NULL;
	if (!RegQueryValueExW(key, name, NULL, NULL, data, size))
		return data;
	crypt_free(data);
	return NULL;
}

static DWORD info_number(HKEY key, LPCWSTR name)
{
	DWORD value = 0, size = sizeof value, kind;

	return !RegQueryValueExW(key, name, NULL, &kind, (BYTE *)&value, &size) && kind == REG_DWORD ? value : 0;
}

/* The infos stay for as long as the library does, as programs keep pointers to them. */
static struct registered *read_info(HKEY parent, const WCHAR *name)
{
	struct registered *item = crypt_allocate(sizeof *item);
	DWORD size, at;
	HKEY key;

	if (!item || RegOpenKeyExW(parent, name, 0, KEY_READ, &key)) {
		crypt_free(item);
		return NULL;
	}
	for (at = 0; name[at] && name[at] != '!'; ++at)
		item->oid[at] = (char)name[at];
	if (name[at])
		while (name[++at] >= '0' && name[at] <= '9')
			item->info.dwGroupId = item->info.dwGroupId * 10 + (DWORD)(name[at] - '0');
	item->info.cbSize = sizeof item->info;
	item->info.pszOID = item->oid;
	item->info.pwszName = info_value(key, L"Name", REG_SZ, &size);
	item->info.Algid = info_number(key, L"Algid");
	item->info.ExtraInfo.pbData = info_value(key, L"ExtraInfo", REG_BINARY, &item->info.ExtraInfo.cbData);
	item->info.pwszCNGAlgid = info_value(key, L"CNGAlgid", REG_SZ, &size);
	item->info.pwszCNGExtraAlgid = info_value(key, L"CNGExtraAlgid", REG_SZ, &size);
	item->before = (info_number(key, L"Flags") & CRYPT_INSTALL_OID_INFO_BEFORE_FLAG) != 0;
	RegCloseKey(key);
	return item;
}

static BOOL CALLBACK read_registered(INIT_ONCE *control, void *parameter, void **context)
{
	struct registered **end = &registered;
	WCHAR name[NAME_ROOM];
	DWORD index, length;
	HKEY key;

	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, INFO_KEY, 0, KEY_READ, &key))
		return TRUE;
	for (index = 0; length = NAME_ROOM, !RegEnumKeyExW(key, index, name, &length, NULL, NULL, NULL, NULL); ++index)
		if ((*end = read_info(key, name)))
			end = &(*end)->next;
	RegCloseKey(key);
	return TRUE;
}
