/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven key storage component: secrets sealed for whoever a descriptor names. The user, the logon and the machine can be named here;
 * accounts of a domain need its key service. */
#include "storage.h"

#define DESCRIPTOR_MAGIC 0x4353444e
#define STREAM_MAGIC 0x4d525453
#define SEALED_MAGIC 0x314c5352

struct descriptor {
	DWORD magic;
	BOOL machine;
	WCHAR rule[1];
};

/* In front of a sealed secret: the rule it was sealed under, with its zero, and then the sealed bytes. */
struct sealed_header {
	DWORD magic, rule_size;
};

typedef SECURITY_STATUS (WINAPI *stream_output)(void *context, const BYTE *data, SIZE_T size, BOOL last);

struct stream_information {
	stream_output output;
	void *context;
};

struct stream {
	DWORD magic;
	struct stream_information target;
	struct descriptor *descriptor;
	BOOL opens;
	BYTE *data;
	SIZE_T size;
};

static struct descriptor *make_descriptor(const WCHAR *rule)
{
	struct descriptor *descriptor = take(sizeof *descriptor + lstrlenW(rule) * sizeof(WCHAR));
	if (!descriptor)
		return NULL;
	descriptor->magic = DESCRIPTOR_MAGIC;
	descriptor->machine = !lstrcmpiW(rule, L"LOCAL=machine");
	lstrcpyW(descriptor->rule, rule);
	return descriptor;
}

SECURITY_STATUS WINAPI NCryptCreateProtectionDescriptor(LPCWSTR rule, DWORD flags, void **out)
{
	if (!rule || !out)
		return NTE_INVALID_PARAMETER;
	if (lstrcmpiW(rule, L"LOCAL=user") && lstrcmpiW(rule, L"LOCAL=machine") && lstrcmpiW(rule, L"LOCAL=logon"))
		return CompareStringOrdinal(rule, 4, L"SID=", 4, TRUE) == CSTR_EQUAL ? NTE_ENCRYPTION_FAILURE : NTE_NOT_SUPPORTED;
	*out = make_descriptor(rule);
	return *out ? ERROR_SUCCESS : NTE_NO_MEMORY;
}

SECURITY_STATUS WINAPI NCryptCloseProtectionDescriptor(void *handle)
{
	struct descriptor *descriptor = handle;
	if (!descriptor || descriptor->magic != DESCRIPTOR_MAGIC)
		return NTE_INVALID_HANDLE;
	descriptor->magic = 0;
	give_back(descriptor);
	return ERROR_SUCCESS;
}

/* Memory a program frees itself: with its own function, or as a local block. */
static void *take_for(const NCRYPT_ALLOC_PARA *memory, SIZE_T size)
{
	return memory && memory->pfnAlloc ? memory->pfnAlloc(size) : LocalAlloc(0, size);
}

SECURITY_STATUS WINAPI NCryptGetProtectionDescriptorInfo(void *handle, const NCRYPT_ALLOC_PARA *memory, DWORD kind, void **out)
{
	const struct descriptor *descriptor = handle;
	if (!descriptor || descriptor->magic != DESCRIPTOR_MAGIC)
		return NTE_INVALID_HANDLE;
	/* The only kind is the rule as text. */
	if (kind != 1 || !out)
		return NTE_INVALID_PARAMETER;
	*out = take_for(memory, (lstrlenW(descriptor->rule) + 1) * sizeof(WCHAR));
	if (!*out)
		return NTE_NO_MEMORY;
	lstrcpyW(*out, descriptor->rule);
	return ERROR_SUCCESS;
}
