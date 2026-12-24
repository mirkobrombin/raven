/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* tdh.dll: the descriptions of trace events, on a machine where no provider has registered any. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define EXPORT __declspec(dllexport)

/* The size a list needs when it has no entries: the two counts before them. */
EXPORT ULONG WINAPI TdhEnumerateProviders(void *buffer, ULONG *size)
{
	const ULONG room = size ? *size : 0;
	if (!size)
		return ERROR_INVALID_PARAMETER;
	*size = 2 * sizeof(ULONG);
	if (room < *size)
		return ERROR_INSUFFICIENT_BUFFER;
	if (!buffer)
		return ERROR_INVALID_PARAMETER;
	((ULONG *)buffer)[0] = ((ULONG *)buffer)[1] = 0;
	return ERROR_SUCCESS;
}

EXPORT ULONG WINAPI TdhGetEventInformation(void *event, ULONG count, void *context, void *buffer, ULONG *size)
{
	return event && size ? ERROR_NOT_FOUND : ERROR_INVALID_PARAMETER;
}

EXPORT ULONG WINAPI TdhGetEventMapInformation(void *event, LPWSTR name, void *buffer, ULONG *size)
{
	return event && name && size ? ERROR_NOT_FOUND : ERROR_INVALID_PARAMETER;
}

EXPORT ULONG WINAPI TdhGetProperty(void *event, ULONG count, void *context, ULONG descriptors, void *descriptor, ULONG size, BYTE *buffer)
{
	return event && descriptor ? ERROR_NOT_FOUND : ERROR_INVALID_PARAMETER;
}

EXPORT ULONG WINAPI TdhGetPropertySize(void *event, ULONG count, void *context, ULONG descriptors, void *descriptor, ULONG *size)
{
	return event && descriptor && size ? ERROR_NOT_FOUND : ERROR_INVALID_PARAMETER;
}

EXPORT ULONG WINAPI TdhEnumerateProviderFieldInformation(GUID *provider, int field, void *buffer, ULONG *size)
{
	return provider && size ? ERROR_NOT_FOUND : ERROR_INVALID_PARAMETER;
}

EXPORT ULONG WINAPI TdhQueryProviderFieldInformation(GUID *provider, ULONGLONG value, int field, void *buffer, ULONG *size)
{
	return provider && size ? ERROR_NOT_FOUND : ERROR_INVALID_PARAMETER;
}

EXPORT ULONG WINAPI TdhEnumerateManifestProviderEvents(GUID *provider, void *buffer, ULONG *size)
{
	return provider && size ? ERROR_NOT_FOUND : ERROR_INVALID_PARAMETER;
}

EXPORT ULONG WINAPI TdhGetManifestEventInformation(GUID *provider, void *event, void *buffer, ULONG *size)
{
	return provider && event && size ? ERROR_NOT_FOUND : ERROR_INVALID_PARAMETER;
}

EXPORT ULONG WINAPI TdhFormatProperty(void *information, void *map, ULONG pointer, USHORT in, USHORT out, USHORT length, USHORT size, BYTE *data,
	ULONG *buffer_size, WCHAR *buffer, USHORT *consumed)
{
	return information && buffer_size && consumed ? ERROR_NOT_FOUND : ERROR_INVALID_PARAMETER;
}

EXPORT ULONG WINAPI TdhLoadManifest(LPWSTR manifest) { return manifest ? ERROR_NOT_SUPPORTED : ERROR_INVALID_PARAMETER; }
EXPORT ULONG WINAPI TdhUnloadManifest(LPWSTR manifest) { return manifest ? ERROR_NOT_FOUND : ERROR_INVALID_PARAMETER; }
EXPORT ULONG WINAPI TdhLoadManifestFromBinary(LPWSTR binary) { return binary ? ERROR_NOT_SUPPORTED : ERROR_INVALID_PARAMETER; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) { return TRUE; }
