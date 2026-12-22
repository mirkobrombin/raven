/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven key storage component: the properties of providers and keys. The ones a program makes up are kept with the key. */
#include "storage.h"
#include <sddl.h>

static struct property **custom(struct key *key, const WCHAR *name)
{
	struct property **at = &key->properties;
	while (*at && lstrcmpW((*at)->name, name))
		at = &(*at)->next;
	return at;
}

SECURITY_STATUS set_custom_property(struct key *key, const WCHAR *name, const void *data, DWORD size, DWORD flags)
{
	struct property **at = custom(key, name), *old = *at, *made;
	if (lstrlenW(name) >= PROPERTY_LENGTH || size > NCRYPT_MAX_PROPERTY_DATA)
		return NTE_INVALID_PARAMETER;
	made = take(sizeof *made + size);
	if (!made)
		return NTE_NO_MEMORY;
	made->flags = flags;
	made->size = size;
	lstrcpyW(made->name, name);
	if (size)
		memcpy(made->data, data, size);
	made->next = old ? old->next : NULL;
	*at = made;
	give_back(old);
	return ERROR_SUCCESS;
}

static SECURITY_STATUS give_text(const WCHAR *text, void *out, DWORD room, DWORD *needed)
{
	return give(text, (lstrlenW(text) + 1) * sizeof(WCHAR), out, room, needed);
}

static SECURITY_STATUS give_number(DWORD value, void *out, DWORD room, DWORD *needed)
{
	return give(&value, sizeof value, out, room, needed);
}

static SECURITY_STATUS provider_property(const WCHAR *name, void *out, DWORD room, DWORD *needed)
{
	if (!lstrcmpW(name, NCRYPT_NAME_PROPERTY))
		return give_text(MS_KEY_STORAGE_PROVIDER, out, room, needed);
	if (!lstrcmpW(name, NCRYPT_IMPL_TYPE_PROPERTY))
		return give_number(NCRYPT_IMPL_SOFTWARE_FLAG, out, room, needed);
	if (!lstrcmpW(name, NCRYPT_VERSION_PROPERTY))
		return give_number(0x10000, out, room, needed);
	if (!lstrcmpW(name, NCRYPT_MAX_NAME_LENGTH_PROPERTY))
		return give_number(NCRYPT_MAX_KEY_NAME_LENGTH, out, room, needed);
	if (!lstrcmpW(name, NCRYPT_SECURITY_DESCR_SUPPORT_PROPERTY))
		return give_number(1, out, room, needed);
	return NTE_NOT_SUPPORTED;
}

/* The one a key has until it is given another: the system, the administrators and its owner may do everything. */
static SECURITY_STATUS give_descriptor(struct key *key, void *out, DWORD room, DWORD *needed)
{
	const struct property *known = *custom(key, NCRYPT_SECURITY_DESCR_PROPERTY);
	PSECURITY_DESCRIPTOR made;
	SECURITY_STATUS status;
	ULONG size;
	if (known)
		return give(known->data, known->size, out, room, needed);
	if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:BAG:BAD:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;OW)", 1, &made, &size))
		return NTE_INTERNAL_ERROR;
	status = give(made, size, out, room, needed);
	LocalFree(made);
	return status;
}

static SECURITY_STATUS file_property(const struct key *key, const WCHAR *name, void *out, DWORD room, DWORD *needed)
{
	WCHAR path[MAX_PATH];
	const WCHAR *leaf;
	WIN32_FILE_ATTRIBUTE_DATA found;
	if (!key->saved || !key_file(key->name, key->machine, path, &leaf))
		return NTE_NOT_FOUND;
	if (!lstrcmpW(name, NCRYPT_UNIQUE_NAME_PROPERTY))
		return give_text(leaf, out, room, needed);
	return GetFileAttributesExW(path, GetFileExInfoStandard, &found) ? give(&found.ftLastWriteTime, sizeof found.ftLastWriteTime, out, room, needed) : NTE_NOT_FOUND;
}
