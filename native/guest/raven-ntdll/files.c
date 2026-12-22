/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: files by their native names, the locks on their bytes, and the extended attributes no file here has. */
#include "ntdll_private.h"

typedef struct {
	LARGE_INTEGER CreationTime, LastAccessTime, LastWriteTime, ChangeTime;
	ULONG FileAttributes;
} FILE_BASIC;

typedef struct {
	LARGE_INTEGER CreationTime, LastAccessTime, LastWriteTime, ChangeTime, AllocationSize, EndOfFile;
	ULONG FileAttributes;
} FILE_NETWORK_OPEN;

/* The path of a native name for the Win32 calls: \\?\ for \??\, and before it the directory a relative name starts in. */
static NTSTATUS win32_name(const OBJECT_ATTRIBUTES *attributes, WCHAR **result)
{
	const UNICODE_STRING *name = attributes->ObjectName;
	const SIZE_T length = name ? name->Length / sizeof(WCHAR) : 0;
	DWORD before = 0;
	*result = NULL;
	if (attributes->Length != sizeof *attributes || (!length && !attributes->RootDirectory))
		return STATUS_INVALID_PARAMETER;
	if (attributes->RootDirectory && !(before = GetFinalPathNameByHandleW(attributes->RootDirectory, NULL, 0, 0)))
		return last_status();
	WCHAR *path = allocate((before + length + 2) * sizeof(WCHAR));
	if (!path)
		return STATUS_NO_MEMORY;
	if (attributes->RootDirectory) {
		before = GetFinalPathNameByHandleW(attributes->RootDirectory, path, before + 1, 0);
		if (length)
			path[before++] = '\\';
	} else if (length < 4 || name->Buffer[0] != '\\' || name->Buffer[1] != '?' || name->Buffer[2] != '?' || name->Buffer[3] != '\\') {
		release(path);
		return STATUS_OBJECT_PATH_SYNTAX_BAD;
	}
	CopyMemory(path + before, name ? name->Buffer : NULL, length * sizeof(WCHAR));
	if (!attributes->RootDirectory)
		path[1] = '\\';
	*result = path;
	return STATUS_SUCCESS;
}

static NTSTATUS attributes_of(const OBJECT_ATTRIBUTES *attributes, WIN32_FILE_ATTRIBUTE_DATA *data)
{
	WCHAR *path;
	NTSTATUS status = win32_name(attributes, &path);
	if (NT_SUCCESS(status))
		status = done(GetFileAttributesExW(path, GetFileExInfoStandard, data));
	release(path);
	return status;
}

static LARGE_INTEGER joined(DWORD high, DWORD low)
{
	return (LARGE_INTEGER){.HighPart = (LONG)high, .LowPart = low};
}

NATIVE(NTSTATUS) NtQueryAttributesFile(const OBJECT_ATTRIBUTES *attributes, FILE_BASIC *basic)
{
	WIN32_FILE_ATTRIBUTE_DATA data;
	const NTSTATUS status = attributes_of(attributes, &data);
	if (!NT_SUCCESS(status))
		return status;
	basic->CreationTime = joined(data.ftCreationTime.dwHighDateTime, data.ftCreationTime.dwLowDateTime);
	basic->LastAccessTime = joined(data.ftLastAccessTime.dwHighDateTime, data.ftLastAccessTime.dwLowDateTime);
	basic->LastWriteTime = basic->ChangeTime = joined(data.ftLastWriteTime.dwHighDateTime, data.ftLastWriteTime.dwLowDateTime);
	basic->FileAttributes = data.dwFileAttributes;
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) NtQueryFullAttributesFile(const OBJECT_ATTRIBUTES *attributes, FILE_NETWORK_OPEN *file)
{
	WIN32_FILE_ATTRIBUTE_DATA data;
	const NTSTATUS status = attributes_of(attributes, &data);
	if (!NT_SUCCESS(status))
		return status;
	file->CreationTime = joined(data.ftCreationTime.dwHighDateTime, data.ftCreationTime.dwLowDateTime);
	file->LastAccessTime = joined(data.ftLastAccessTime.dwHighDateTime, data.ftLastAccessTime.dwLowDateTime);
	file->LastWriteTime = file->ChangeTime = joined(data.ftLastWriteTime.dwHighDateTime, data.ftLastWriteTime.dwLowDateTime);
	file->EndOfFile = joined(data.nFileSizeHigh, data.nFileSizeLow);
	file->AllocationSize.QuadPart = (file->EndOfFile.QuadPart + 4095) & ~4095LL;
	file->FileAttributes = data.dwFileAttributes;
	return STATUS_SUCCESS;
}
