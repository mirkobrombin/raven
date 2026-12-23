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

/* What a search looks for: a key of some kind, or whoever is told of every info. */
struct search {
	DWORD kind, group, length;
	const void *key;
	PFN_CRYPT_ENUM_OID_INFO tell;
	void *argument;
};

static BOOL same_name(LPCWSTR one, LPCWSTR other)
{
	return one && other && *one && !lstrcmpiW(one, other);
}

/* The second algorithm of a signature is that of the public key. */
static ALG_ID public_algorithm(const CRYPT_OID_INFO *info)
{
	return info->ExtraInfo.cbData >= sizeof(ALG_ID) ? *(const ALG_ID *)info->ExtraInfo.pbData : 0;
}

static BOOL matches(const struct search *search, const CRYPT_OID_INFO *info)
{
	const ALG_ID *algorithms = search->key;
	const LPCWSTR *names = search->key;

	if (search->group && search->group != info->dwGroupId)
		return FALSE;
	/* The ciphers of one kind differ by the length of their keys. */
	if (search->length && info->dwGroupId == CRYPT_ENCRYPT_ALG_OID_GROUP_ID && info->ExtraInfo.cbData >= sizeof(DWORD) &&
		*(const DWORD *)info->ExtraInfo.pbData != search->length)
		return FALSE;
	switch (search->kind) {
	case CRYPT_OID_INFO_OID_KEY:
		return !lstrcmpA(info->pszOID, search->key);
	case CRYPT_OID_INFO_NAME_KEY:
		return same_name(info->pwszName, search->key);
	case CRYPT_OID_INFO_ALGID_KEY:
		return info->dwGroupId != CRYPT_SIGN_ALG_OID_GROUP_ID && info->Algid == *algorithms;
	case CRYPT_OID_INFO_SIGN_KEY:
		return info->dwGroupId == CRYPT_SIGN_ALG_OID_GROUP_ID && info->Algid == algorithms[0] && public_algorithm(info) == algorithms[1];
	case CRYPT_OID_INFO_CNG_ALGID_KEY:
		return info->dwGroupId != CRYPT_SIGN_ALG_OID_GROUP_ID && same_name(info->pwszCNGAlgid, search->key);
	case CRYPT_OID_INFO_CNG_SIGN_KEY:
		return info->dwGroupId == CRYPT_SIGN_ALG_OID_GROUP_ID && same_name(info->pwszCNGAlgid, names[0]) && same_name(info->pwszCNGExtraAlgid, names[1]);
	}
	return FALSE;
}

/* An info ends the search when it is the one looked for or when the program has seen enough. */
static BOOL is_last(const struct search *search, const CRYPT_OID_INFO *info)
{
	if (!search->tell)
		return matches(search, info);
	return (!search->group || search->group == info->dwGroupId) && !search->tell(info, search->argument);
}

static const CRYPT_OID_INFO *search_registered(const struct search *search, BOOL before)
{
	const struct registered *item;

	for (item = registered; item; item = item->next)
		if (item->before == before && is_last(search, &item->info))
			return &item->info;
	return NULL;
}

static const CRYPT_OID_INFO *search_infos(const struct search *search)
{
	const CRYPT_OID_INFO *known, *found;
	DWORD count = 0, index;

	InitOnceExecuteOnce(&once, read_registered, NULL, NULL);
	if ((found = search_registered(search, TRUE)))
		return found;
	known = RavenIdentifiers(&count);
	for (index = 0; known && index < count; ++index)
		if (is_last(search, &known[index]))
			return &known[index];
	return search_registered(search, FALSE);
}

PCCRYPT_OID_INFO WINAPI CryptFindOIDInfo(DWORD kind, void *key, DWORD group)
{
	const DWORD length = (group & CRYPT_OID_INFO_OID_GROUP_BIT_LEN_MASK) >> CRYPT_OID_INFO_OID_GROUP_BIT_LEN_SHIFT;
	const struct search search = {kind & ~CRYPT_OID_INFO_OID_KEY_FLAGS_MASK, group & 0xffff, length, key, NULL, NULL};

	return key ? search_infos(&search) : NULL;
}

BOOL WINAPI CryptEnumOIDInfo(DWORD group, DWORD flags, void *argument, PFN_CRYPT_ENUM_OID_INFO tell)
{
	const struct search search = {0, group, 0, NULL, tell, argument};

	if (!tell)
		return fail((DWORD)E_INVALIDARG);
	return !search_infos(&search);
}

static BOOL info_name(const CRYPT_OID_INFO *info, char *name)
{
	const DWORD length = info && info->cbSize >= FIELD_OFFSET(CRYPT_OID_INFO, pwszCNGAlgid) && info->pszOID ? lstrlenA(info->pszOID) : 0;

	if (!length || !info->dwGroupId || length + 12 > NAME_ROOM)
		return fail((DWORD)E_INVALIDARG);
	lstrcpyA(name, info->pszOID);
	name[length] = '!';
	put_decimal(name + length + 1, info->dwGroupId, 1);
	return TRUE;
}

static LSTATUS put_text(HKEY key, LPCWSTR name, LPCWSTR text)
{
	return text && *text ? RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)text, (lstrlenW(text) + 1) * sizeof *text) : ERROR_SUCCESS;
}

static LSTATUS put_number(HKEY key, LPCWSTR name, DWORD value)
{
	return value ? RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE *)&value, sizeof value) : ERROR_SUCCESS;
}

BOOL WINAPI CryptRegisterOIDInfo(PCCRYPT_OID_INFO info, DWORD flags)
{
	char name[NAME_ROOM];
	LSTATUS status;
	HKEY infos, key;

	if (!info_name(info, name))
		return FALSE;
	status = RegCreateKeyExW(HKEY_LOCAL_MACHINE, INFO_KEY, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &infos, NULL);
	if (status)
		return fail(status);
	status = RegCreateKeyExA(infos, name, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &key, NULL);
	RegCloseKey(infos);
	if (status)
		return fail(status);
	status = put_text(key, L"Name", info->pwszName);
	if (!status)
		status = put_number(key, L"Algid", info->Algid);
	if (!status && info->ExtraInfo.cbData)
		status = RegSetValueExW(key, L"ExtraInfo", 0, REG_BINARY, info->ExtraInfo.pbData, info->ExtraInfo.cbData);
	if (!status)
		status = put_number(key, L"Flags", flags);
	if (!status && info->cbSize >= sizeof *info)
		status = put_text(key, L"CNGAlgid", info->pwszCNGAlgid);
	if (!status && info->cbSize >= sizeof *info)
		status = put_text(key, L"CNGExtraAlgid", info->pwszCNGExtraAlgid);
	RegCloseKey(key);
	return !status || fail(status);
}

BOOL WINAPI CryptUnregisterOIDInfo(PCCRYPT_OID_INFO info)
{
	char name[NAME_ROOM];
	LSTATUS status;
	HKEY infos;

	if (!info_name(info, name))
		return FALSE;
	status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, INFO_KEY, 0, KEY_READ | KEY_WRITE, &infos);
	if (status)
		return fail(status);
	status = RegDeleteKeyA(infos, name);
	RegCloseKey(infos);
	return !status || fail(status);
}
