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

static SECURITY_STATUS key_property(struct key *key, const WCHAR *name, void *out, DWORD room, DWORD *needed, DWORD flags)
{
	const struct property *known;
	DWORD size = 0;
	NTSTATUS status;
	if (!(flags & NCRYPT_PERSIST_ONLY_FLAG)) {
		if (!lstrcmpW(name, NCRYPT_NAME_PROPERTY))
			return key->name[0] ? give_text(key->name, out, room, needed) : NTE_NOT_SUPPORTED;
		if (!lstrcmpW(name, NCRYPT_ALGORITHM_PROPERTY))
			return give_text(key->algorithm->name, out, room, needed);
		if (!lstrcmpW(name, NCRYPT_ALGORITHM_GROUP_PROPERTY))
			return give_text(key->algorithm->group, out, room, needed);
		if (!lstrcmpW(name, NCRYPT_LENGTH_PROPERTY))
			return give_number(key->bits, out, room, needed);
		if (!lstrcmpW(name, NCRYPT_LENGTHS_PROPERTY)) {
			const NCRYPT_SUPPORTED_LENGTHS lengths = {key->algorithm->least, key->algorithm->most, key->algorithm->step, key->algorithm->usual};
			return give(&lengths, sizeof lengths, out, room, needed);
		}
		if (!lstrcmpW(name, NCRYPT_BLOCK_LENGTH_PROPERTY))
			return give_number(!lstrcmpW(key->algorithm->name, L"AES") ? 16 : !lstrcmpW(key->algorithm->name, L"3DES") ? 8 : (key->bits + 7) / 8, out, room, needed);
		if (!lstrcmpW(name, NCRYPT_EXPORT_POLICY_PROPERTY))
			return give_number(key->policy, out, room, needed);
		if (!lstrcmpW(name, NCRYPT_KEY_USAGE_PROPERTY))
			return give_number(key->usage, out, room, needed);
		if (!lstrcmpW(name, NCRYPT_KEY_TYPE_PROPERTY))
			return give_number(key->machine ? NCRYPT_MACHINE_KEY_FLAG : 0, out, room, needed);
		if (!lstrcmpW(name, NCRYPT_IMPL_TYPE_PROPERTY))
			return give_number(NCRYPT_IMPL_SOFTWARE_FLAG, out, room, needed);
		if (!lstrcmpW(name, NCRYPT_PROVIDER_HANDLE_PROPERTY))
			return give(&key->provider, sizeof key->provider, out, room, needed);
		if (!lstrcmpW(name, NCRYPT_CHAINING_MODE_PROPERTY))
			return key->algorithm->operations == NCRYPT_CIPHER_OPERATION ? give_text(key->mode, out, room, needed) : NTE_NOT_SUPPORTED;
		if (!lstrcmpW(name, NCRYPT_UNIQUE_NAME_PROPERTY) || !lstrcmpW(name, NCRYPT_LAST_MODIFIED_PROPERTY))
			return file_property(key, name, out, room, needed);
		if (!lstrcmpW(name, NCRYPT_SECURITY_DESCR_PROPERTY))
			return give_descriptor(key, out, room, needed);
		if (!lstrcmpW(name, L"ECCCurveName") && !key->handle && key->curve[0])
			return give_text(key->curve, out, room, needed);
		/* What the primitives say of a key too. */
		if (key->handle && (!lstrcmpW(name, L"ECCCurveName") || !lstrcmpW(name, L"SignatureLength") || !lstrcmpW(name, NCRYPT_AUTH_TAG_LENGTH))) {
			status = BCryptGetProperty(key->handle, name, out, room, &size, 0);
			*needed = size;
			return security_status(status);
		}
	}
	known = *custom(key, name);
	return known ? give(known->data, known->size, out, room, needed) : NTE_NOT_FOUND;
}

SECURITY_STATUS WINAPI NCryptGetProperty(NCRYPT_HANDLE handle, LPCWSTR name, PBYTE out, DWORD room, DWORD *needed, DWORD flags)
{
	struct key *key = key_of(handle);
	if (!key && !is_provider(handle))
		return NTE_INVALID_HANDLE;
	if (!name || !needed)
		return NTE_INVALID_PARAMETER;
	*needed = 0;
	return key ? key_property(key, name, out, room, needed, flags) : provider_property(name, out, room, needed);
}

static SECURITY_STATUS set_text(WCHAR *text, const BYTE *in, DWORD size)
{
	const DWORD length = size / sizeof(WCHAR);
	if (!length || length > ALGORITHM_LENGTH)
		return NTE_INVALID_PARAMETER;
	memcpy(text, in, length * sizeof(WCHAR));
	text[length < ALGORITHM_LENGTH ? length : ALGORITHM_LENGTH - 1] = 0;
	return ERROR_SUCCESS;
}

static BOOL fits(const struct algorithm *algorithm, DWORD bits)
{
	return bits >= algorithm->least && bits <= algorithm->most && (!algorithm->step || !((bits - algorithm->least) % algorithm->step));
}

/* Answers whether the property is one the storage knows by itself. */
static BOOL set_known(struct key *key, const WCHAR *name, const BYTE *in, DWORD size, SECURITY_STATUS *status)
{
	DWORD number = 0;
	if (size >= sizeof number)
		memcpy(&number, in, sizeof number);
	*status = size == sizeof number ? ERROR_SUCCESS : NTE_INVALID_PARAMETER;
	if (!lstrcmpW(name, NCRYPT_LENGTH_PROPERTY)) {
		if (*status == ERROR_SUCCESS)
			*status = key->ready || key->handle ? NTE_BAD_KEY_STATE : !fits(key->algorithm, number) ? NTE_NOT_SUPPORTED : ERROR_SUCCESS;
		if (*status == ERROR_SUCCESS)
			key->bits = number;
	} else if (!lstrcmpW(name, NCRYPT_EXPORT_POLICY_PROPERTY)) {
		if (*status == ERROR_SUCCESS)
			key->policy = number;
	} else if (!lstrcmpW(name, NCRYPT_KEY_USAGE_PROPERTY)) {
		if (*status == ERROR_SUCCESS)
			key->usage = number;
	} else if (!lstrcmpW(name, L"ECCCurveName")) {
		*status = key->handle ? NTE_BAD_KEY_STATE : set_text(key->curve, in, size);
	} else if (!lstrcmpW(name, NCRYPT_CHAINING_MODE_PROPERTY)) {
		*status = key->algorithm->operations == NCRYPT_CIPHER_OPERATION ? set_text(key->mode, in, size) : NTE_NOT_SUPPORTED;
		if (*status == ERROR_SUCCESS && key->handle)
			*status = security_status(BCryptSetProperty(key->handle, BCRYPT_CHAINING_MODE, (BYTE *)key->mode, (lstrlenW(key->mode) + 1) * sizeof(WCHAR), 0));
	} else if (!lstrcmpW(name, NCRYPT_ALGORITHM_PROPERTY) || !lstrcmpW(name, NCRYPT_ALGORITHM_GROUP_PROPERTY) || !lstrcmpW(name, NCRYPT_NAME_PROPERTY) || !lstrcmpW(name, NCRYPT_UNIQUE_NAME_PROPERTY)) {
		*status = NTE_NOT_SUPPORTED;
	} else {
		return FALSE;
	}
	return TRUE;
}

SECURITY_STATUS WINAPI NCryptSetProperty(NCRYPT_HANDLE handle, LPCWSTR name, PBYTE in, DWORD size, DWORD flags)
{
	struct key *key = key_of(handle);
	SECURITY_STATUS status;
	/* The window that would own a question and the reason for it: no question is ever asked. */
	const BOOL about_questions = name && (!lstrcmpW(name, NCRYPT_WINDOW_HANDLE_PROPERTY) || !lstrcmpW(name, NCRYPT_USE_CONTEXT_PROPERTY));
	if (!key && !is_provider(handle))
		return NTE_INVALID_HANDLE;
	if (!name || (!in && size))
		return NTE_INVALID_PARAMETER;
	if (about_questions)
		return ERROR_SUCCESS;
	if (!key)
		return NTE_NOT_SUPPORTED;
	if (flags & NCRYPT_PERSIST_ONLY_FLAG || !set_known(key, name, in, size, &status))
		status = set_custom_property(key, name, in, size, flags & (NCRYPT_PERSIST_FLAG | NCRYPT_PERSIST_ONLY_FLAG));
	if (status == ERROR_SUCCESS && key->saved && flags & (NCRYPT_PERSIST_FLAG | NCRYPT_PERSIST_ONLY_FLAG))
		status = save_key(key);
	return status;
}
