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

SECURITY_STATUS WINAPI NCryptProtectSecret(void *handle, DWORD flags, const BYTE *data, ULONG size, const NCRYPT_ALLOC_PARA *memory, HWND window, BYTE **out, ULONG *out_size)
{
	const struct descriptor *descriptor = handle;
	DATA_BLOB plain = {size, (BYTE *)data}, sealed;
	struct sealed_header header = {SEALED_MAGIC};
	if (!descriptor || descriptor->magic != DESCRIPTOR_MAGIC)
		return NTE_INVALID_HANDLE;
	if (!data || !size || !out || !out_size)
		return NTE_INVALID_PARAMETER;
	if (!CryptProtectData(&plain, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN | (descriptor->machine ? CRYPTPROTECT_LOCAL_MACHINE : 0), &sealed))
		return NTE_ENCRYPTION_FAILURE;
	header.rule_size = (lstrlenW(descriptor->rule) + 1) * sizeof(WCHAR);
	*out = take_for(memory, sizeof header + header.rule_size + sealed.cbData);
	if (*out) {
		memcpy(*out, &header, sizeof header);
		memcpy(*out + sizeof header, descriptor->rule, header.rule_size);
		memcpy(*out + sizeof header + header.rule_size, sealed.pbData, sealed.cbData);
		*out_size = sizeof header + header.rule_size + sealed.cbData;
	}
	LocalFree(sealed.pbData);
	return *out ? ERROR_SUCCESS : NTE_NO_MEMORY;
}

SECURITY_STATUS WINAPI NCryptUnprotectSecret(void **descriptor, DWORD flags, const BYTE *data, ULONG size, const NCRYPT_ALLOC_PARA *memory, HWND window, BYTE **out, ULONG *out_size)
{
	/* Asked for the descriptor alone. */
	const BOOL only_rule = flags & 1;
	struct sealed_header header;
	const WCHAR *rule = (const WCHAR *)(data + sizeof header);
	DATA_BLOB sealed, plain;
	if (!data || (!only_rule && (!out || !out_size)))
		return NTE_INVALID_PARAMETER;
	if (size < sizeof header)
		return NTE_BAD_DATA;
	memcpy(&header, data, sizeof header);
	if (header.magic != SEALED_MAGIC || header.rule_size > size - sizeof header || header.rule_size < sizeof(WCHAR) || header.rule_size % sizeof(WCHAR) || rule[header.rule_size / sizeof(WCHAR) - 1])
		return NTE_BAD_DATA;
	if (!only_rule) {
		sealed.pbData = (BYTE *)data + sizeof header + header.rule_size;
		sealed.cbData = size - sizeof header - header.rule_size;
		if (!CryptUnprotectData(&sealed, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &plain))
			return NTE_DECRYPTION_FAILURE;
		*out = take_for(memory, plain.cbData);
		if (*out)
			memcpy(*out, plain.pbData, plain.cbData);
		*out_size = plain.cbData;
		SecureZeroMemory(plain.pbData, plain.cbData);
		LocalFree(plain.pbData);
		if (!*out)
			return NTE_NO_MEMORY;
	}
	if (descriptor && !(*descriptor = make_descriptor(rule)))
		return NTE_NO_MEMORY;
	return ERROR_SUCCESS;
}

static SECURITY_STATUS open_stream(struct descriptor *descriptor, const struct stream_information *target, BOOL opens, void **out)
{
	struct stream *stream;
	if (!target || !target->output || !out)
		return NTE_INVALID_PARAMETER;
	stream = take(sizeof *stream);
	if (!stream)
		return NTE_NO_MEMORY;
	stream->magic = STREAM_MAGIC;
	stream->target = *target;
	stream->opens = opens;
	stream->descriptor = descriptor ? make_descriptor(descriptor->rule) : NULL;
	*out = stream;
	return ERROR_SUCCESS;
}

SECURITY_STATUS WINAPI NCryptStreamOpenToProtect(void *descriptor, DWORD flags, HWND window, struct stream_information *target, void **out)
{
	return !descriptor || ((struct descriptor *)descriptor)->magic != DESCRIPTOR_MAGIC ? NTE_INVALID_HANDLE : open_stream(descriptor, target, FALSE, out);
}

SECURITY_STATUS WINAPI NCryptStreamOpenToUnprotect(struct stream_information *target, DWORD flags, HWND window, void **out)
{
	return open_stream(NULL, target, TRUE, out);
}

SECURITY_STATUS WINAPI NCryptStreamClose(void *handle)
{
	struct stream *stream = handle;
	if (!stream || stream->magic != STREAM_MAGIC)
		return NTE_INVALID_HANDLE;
	if (stream->descriptor)
		NCryptCloseProtectionDescriptor(stream->descriptor);
	if (stream->data)
		SecureZeroMemory(stream->data, stream->size);
	give_back(stream->data);
	stream->magic = 0;
	give_back(stream);
	return ERROR_SUCCESS;
}

/* The secret is worked on as a whole when its last part has come. */
SECURITY_STATUS WINAPI NCryptStreamUpdate(void *handle, const BYTE *data, SIZE_T size, BOOL last)
{
	struct stream *stream = handle;
	BYTE *whole, *result = NULL;
	ULONG result_size;
	SECURITY_STATUS status;
	if (!stream || stream->magic != STREAM_MAGIC)
		return NTE_INVALID_HANDLE;
	if (size > 0x7fffffff - stream->size)
		return NTE_INVALID_PARAMETER;
	whole = take(stream->size + size + 1);
	if (!whole)
		return NTE_NO_MEMORY;
	if (stream->data) {
		memcpy(whole, stream->data, stream->size);
		SecureZeroMemory(stream->data, stream->size);
		give_back(stream->data);
	}
	if (size)
		memcpy(whole + stream->size, data, size);
	stream->data = whole;
	stream->size += size;
	if (!last)
		return ERROR_SUCCESS;
	if (stream->opens)
		status = NCryptUnprotectSecret(NULL, 0, stream->data, (ULONG)stream->size, NULL, NULL, &result, &result_size);
	else
		status = NCryptProtectSecret(stream->descriptor, 0, stream->data, (ULONG)stream->size, NULL, NULL, &result, &result_size);
	if (status == ERROR_SUCCESS)
		status = stream->target.output(stream->target.context, result, result_size, TRUE);
	LocalFree(result);
	return status;
}

/* No names stand for rules on this machine, and nothing here can vouch for a key as a security chip does. */
SECURITY_STATUS WINAPI NCryptQueryProtectionDescriptorName(LPCWSTR name, LPWSTR rule, SIZE_T *size, DWORD flags)
{
	return NTE_NOT_FOUND;
}

SECURITY_STATUS WINAPI NCryptRegisterProtectionDescriptorName(LPCWSTR name, LPCWSTR rule, DWORD flags)
{
	return NTE_NOT_SUPPORTED;
}

SECURITY_STATUS WINAPI NCryptCreateClaim(NCRYPT_KEY_HANDLE key, NCRYPT_KEY_HANDLE authority, DWORD kind, NCryptBufferDesc *list, PBYTE out, DWORD room, DWORD *needed, DWORD flags)
{
	return key_of(key) ? NTE_NOT_SUPPORTED : NTE_INVALID_HANDLE;
}

SECURITY_STATUS WINAPI NCryptVerifyClaim(NCRYPT_KEY_HANDLE key, NCRYPT_KEY_HANDLE authority, DWORD kind, NCryptBufferDesc *list, PBYTE claim, DWORD size, NCryptBufferDesc *out, DWORD flags)
{
	return key_of(key) ? NTE_NOT_SUPPORTED : NTE_INVALID_HANDLE;
}

SECURITY_STATUS WINAPI NCryptKeyDerivation(NCRYPT_KEY_HANDLE key, NCryptBufferDesc *list, PUCHAR out, DWORD room, DWORD *needed, ULONG flags)
{
	return key_of(key) ? NTE_NOT_SUPPORTED : NTE_INVALID_HANDLE;
}
