/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven key storage component: the provider, its algorithms, and what is common to all handles. */
#include "storage.h"

#define ASYMMETRIC (NCRYPT_ASYMMETRIC_ENCRYPTION_OPERATION | NCRYPT_SIGNATURE_OPERATION)

static const struct algorithm algorithms[] = {
	{L"RSA", L"RSA", L"RSAFULLPRIVATEBLOB", NCRYPT_ASYMMETRIC_ENCRYPTION_INTERFACE, ASYMMETRIC, 512, 16384, 64, 2048},
	{L"DH", L"DH", L"DHPRIVATEBLOB", NCRYPT_SECRET_AGREEMENT_INTERFACE, NCRYPT_SECRET_AGREEMENT_OPERATION, 512, 4096, 64, 2048},
	{L"ECDH_P256", L"ECDH", L"ECCPRIVATEBLOB", NCRYPT_SECRET_AGREEMENT_INTERFACE, NCRYPT_SECRET_AGREEMENT_OPERATION, 256, 256, 0, 256},
	{L"ECDH_P384", L"ECDH", L"ECCPRIVATEBLOB", NCRYPT_SECRET_AGREEMENT_INTERFACE, NCRYPT_SECRET_AGREEMENT_OPERATION, 384, 384, 0, 384},
	{L"ECDH_P521", L"ECDH", L"ECCPRIVATEBLOB", NCRYPT_SECRET_AGREEMENT_INTERFACE, NCRYPT_SECRET_AGREEMENT_OPERATION, 521, 521, 0, 521},
	{L"ECDH", L"ECDH", L"ECCPRIVATEBLOB", NCRYPT_SECRET_AGREEMENT_INTERFACE, NCRYPT_SECRET_AGREEMENT_OPERATION, 256, 521, 1, 256},
	{L"ECDSA_P256", L"ECDSA", L"ECCPRIVATEBLOB", NCRYPT_SIGNATURE_INTERFACE, NCRYPT_SIGNATURE_OPERATION, 256, 256, 0, 256},
	{L"ECDSA_P384", L"ECDSA", L"ECCPRIVATEBLOB", NCRYPT_SIGNATURE_INTERFACE, NCRYPT_SIGNATURE_OPERATION, 384, 384, 0, 384},
	{L"ECDSA_P521", L"ECDSA", L"ECCPRIVATEBLOB", NCRYPT_SIGNATURE_INTERFACE, NCRYPT_SIGNATURE_OPERATION, 521, 521, 0, 521},
	{L"ECDSA", L"ECDSA", L"ECCPRIVATEBLOB", NCRYPT_SIGNATURE_INTERFACE, NCRYPT_SIGNATURE_OPERATION, 256, 521, 1, 256},
	{L"AES", L"AES", L"KeyDataBlob", NCRYPT_CIPHER_INTERFACE, NCRYPT_CIPHER_OPERATION, 128, 256, 64, 128},
	{L"3DES", L"3DES", L"KeyDataBlob", NCRYPT_CIPHER_INTERFACE, NCRYPT_CIPHER_OPERATION, 192, 192, 0, 192},
};

void *take(SIZE_T size)
{
	return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);
}

void give_back(void *block)
{
	if (block)
		HeapFree(GetProcessHeap(), 0, block);
}

SECURITY_STATUS security_status(NTSTATUS status)
{
	switch ((DWORD)status) {
	case 0: return ERROR_SUCCESS;
	case 0xc0000008: return NTE_INVALID_HANDLE;
	case 0xc000000d: case 0xc000003e: return NTE_INVALID_PARAMETER;
	case 0xc0000017: return NTE_NO_MEMORY;
	case 0xc0000023: return NTE_BUFFER_TOO_SMALL;
	case 0xc00000bb: return NTE_NOT_SUPPORTED;
	case 0xc0000225: return NTE_NOT_FOUND;
	case 0xc000a000: return NTE_BAD_SIGNATURE;
	case 0xc000a002: return NTE_DECRYPTION_FAILURE;
	default: return NTE_INTERNAL_ERROR;
	}
}

SECURITY_STATUS give(const void *value, DWORD size, void *buffer, DWORD room, DWORD *needed)
{
	if (!needed)
		return NTE_INVALID_PARAMETER;
	*needed = size;
	if (!buffer)
		return ERROR_SUCCESS;
	if (room < size)
		return NTE_BUFFER_TOO_SMALL;
	memcpy(buffer, value, size);
	return ERROR_SUCCESS;
}

const struct algorithm *find_algorithm(const WCHAR *name)
{
	for (DWORD index = 0; name && index < ARRAYSIZE(algorithms); ++index)
		if (!lstrcmpiW(algorithms[index].name, name))
			return &algorithms[index];
	/* The name of keys that only sign, which are RSA keys all the same. */
	return name && !lstrcmpiW(name, L"RSA_SIGN") ? algorithms : NULL;
}

static SRWLOCK objects_lock = SRWLOCK_INIT;
static struct object *objects;

void give_out(struct object *object, DWORD magic)
{
	object->magic = magic;
	AcquireSRWLockExclusive(&objects_lock);
	object->next = objects;
	objects = object;
	ReleaseSRWLockExclusive(&objects_lock);
}

void take_in(struct object *object)
{
	struct object **at;

	AcquireSRWLockExclusive(&objects_lock);
	for (at = &objects; *at; at = &(*at)->next)
		if (*at == object) {
			*at = object->next;
			break;
		}
	ReleaseSRWLockExclusive(&objects_lock);
}

void *find_object(ULONG_PTR handle, DWORD magic)
{
	struct object *at;

	AcquireSRWLockShared(&objects_lock);
	for (at = objects; at && ((ULONG_PTR)at != handle || at->magic != magic); at = at->next)
		;
	ReleaseSRWLockShared(&objects_lock);
	return at;
}

BOOL is_provider(NCRYPT_HANDLE handle)
{
	return find_object(handle, PROVIDER_MAGIC) != NULL;
}

SECURITY_STATUS WINAPI NCryptOpenStorageProvider(NCRYPT_PROV_HANDLE *out, LPCWSTR name, DWORD flags)
{
	struct provider *provider;
	if (!out)
		return NTE_INVALID_PARAMETER;
	/* Keys in a security chip or on a card need the device, which no machine here has. */
	if (name && !lstrcmpiW(name, MS_PLATFORM_KEY_STORAGE_PROVIDER))
		return NTE_DEVICE_NOT_READY;
	if (name && lstrcmpiW(name, MS_KEY_STORAGE_PROVIDER) && lstrcmpiW(name, MS_SMART_CARD_KEY_STORAGE_PROVIDER))
		return NTE_KEYSET_NOT_DEF;
	provider = take(sizeof *provider);
	if (!provider)
		return NTE_NO_MEMORY;
	give_out(&provider->object, PROVIDER_MAGIC);
	*out = (NCRYPT_PROV_HANDLE)provider;
	return ERROR_SUCCESS;
}

SECURITY_STATUS WINAPI NCryptIsAlgSupported(NCRYPT_PROV_HANDLE provider, LPCWSTR name, DWORD flags)
{
	return !is_provider(provider) ? NTE_INVALID_HANDLE : find_algorithm(name) ? ERROR_SUCCESS : NTE_NOT_SUPPORTED;
}

SECURITY_STATUS WINAPI NCryptEnumAlgorithms(NCRYPT_PROV_HANDLE provider, DWORD operations, DWORD *count, NCryptAlgorithmName **out, DWORD flags)
{
	NCryptAlgorithmName *list;
	if (!is_provider(provider))
		return NTE_INVALID_HANDLE;
	if (!count || !out)
		return NTE_INVALID_PARAMETER;
	list = take(sizeof *list * ARRAYSIZE(algorithms));
	if (!list)
		return NTE_NO_MEMORY;
	*count = 0;
	for (DWORD index = 0; index < ARRAYSIZE(algorithms); ++index) {
		if (operations && !(operations & algorithms[index].operations))
			continue;
		list[*count].pszName = (WCHAR *)algorithms[index].name;
		list[*count].dwClass = algorithms[index].interface_id;
		list[(*count)++].dwAlgOperations = algorithms[index].operations;
	}
	*out = list;
	return ERROR_SUCCESS;
}

SECURITY_STATUS WINAPI NCryptEnumStorageProviders(DWORD *count, NCryptProviderName **out, DWORD flags)
{
	static const WCHAR *const names[] = {MS_KEY_STORAGE_PROVIDER, MS_SMART_CARD_KEY_STORAGE_PROVIDER, MS_PLATFORM_KEY_STORAGE_PROVIDER};
	NCryptProviderName *list;
	if (!count || !out)
		return NTE_INVALID_PARAMETER;
	list = take(sizeof *list * ARRAYSIZE(names));
	if (!list)
		return NTE_NO_MEMORY;
	for (*count = 0; *count < ARRAYSIZE(names); ++*count) {
		list[*count].pszName = (WCHAR *)names[*count];
		list[*count].pszComment = (WCHAR *)L"";
	}
	*out = list;
	return ERROR_SUCCESS;
}

SECURITY_STATUS WINAPI NCryptFreeBuffer(PVOID block)
{
	give_back(block);
	return ERROR_SUCCESS;
}

SECURITY_STATUS WINAPI NCryptFreeObject(NCRYPT_HANDLE handle)
{
	struct key *key = key_of(handle);
	struct secret *secret;

	if (key) {
		free_key(key);
	} else if (is_provider(handle)) {
		take_in((struct object *)handle);
		give_back((void *)handle);
	} else if ((secret = find_object(handle, SECRET_MAGIC))) {
		take_in(&secret->object);
		BCryptDestroySecret(secret->handle);
		give_back(secret);
	} else {
		return NTE_INVALID_HANDLE;
	}
	return ERROR_SUCCESS;
}

/* A change of the keys is a change of their folder. */
SECURITY_STATUS WINAPI NCryptNotifyChangeKey(NCRYPT_PROV_HANDLE provider, HANDLE *event, DWORD flags)
{
	WCHAR folder[MAX_PATH];
	if (!is_provider(provider))
		return NTE_INVALID_HANDLE;
	if (!event)
		return NTE_INVALID_PARAMETER;
	if (flags & NCRYPT_UNREGISTER_NOTIFY_FLAG)
		return FindCloseChangeNotification(*event) ? ERROR_SUCCESS : NTE_INVALID_HANDLE;
	if (!(flags & NCRYPT_REGISTER_NOTIFY_FLAG))
		return FindNextChangeNotification(*event) ? ERROR_SUCCESS : NTE_INVALID_HANDLE;
	if (!key_folder(flags & NCRYPT_MACHINE_KEY_FLAG, folder))
		return NTE_INTERNAL_ERROR;
	*event = FindFirstChangeNotificationW(folder, FALSE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE);
	return *event == INVALID_HANDLE_VALUE ? NTE_INTERNAL_ERROR : ERROR_SUCCESS;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	return TRUE;
}
