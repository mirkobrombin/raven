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

NATIVE(NTSTATUS) NtDeleteFile(const OBJECT_ATTRIBUTES *attributes)
{
	WCHAR *path;
	NTSTATUS status = win32_name(attributes, &path);
	if (NT_SUCCESS(status)) {
		const DWORD kind = GetFileAttributesW(path);
		status = done(kind != INVALID_FILE_ATTRIBUTES && (kind & FILE_ATTRIBUTE_DIRECTORY) ? RemoveDirectoryW(path) : DeleteFileW(path));
	}
	release(path);
	return status;
}

static NTSTATUS finished(IO_STATUS_BLOCK *result, NTSTATUS status)
{
	result->Status = status;
	result->Information = 0;
	return status;
}

NATIVE(NTSTATUS) NtFlushBuffersFile(HANDLE file, IO_STATUS_BLOCK *result)
{
	return finished(result, done(FlushFileBuffers(file)));
}

NATIVE(NTSTATUS) NtFlushBuffersFileEx(HANDLE file, ULONG flags, void *parameters, ULONG size, IO_STATUS_BLOCK *result)
{
	return finished(result, done(FlushFileBuffers(file)));
}

NATIVE(NTSTATUS) NtLockFile(HANDLE file, HANDLE event, void *routine, void *context, IO_STATUS_BLOCK *result, const LARGE_INTEGER *offset,
	const LARGE_INTEGER *length, ULONG *key, BOOLEAN at_once, BOOLEAN exclusive)
{
	OVERLAPPED place = {.Offset = offset->LowPart, .OffsetHigh = (DWORD)offset->HighPart};
	const DWORD flags = (at_once ? LOCKFILE_FAIL_IMMEDIATELY : 0) | (exclusive ? LOCKFILE_EXCLUSIVE_LOCK : 0);
	if (routine)
		return STATUS_NOT_SUPPORTED;
	NTSTATUS status = done(LockFileEx(file, flags, 0, length->LowPart, (DWORD)length->HighPart, &place));
	if (status == STATUS_FILE_LOCK_CONFLICT || status == STATUS_PENDING)
		status = STATUS_LOCK_NOT_GRANTED;
	if (event && NT_SUCCESS(status))
		SetEvent(event);
	return finished(result, status);
}

NATIVE(NTSTATUS) NtUnlockFile(HANDLE file, IO_STATUS_BLOCK *result, const LARGE_INTEGER *offset, const LARGE_INTEGER *length, ULONG *key)
{
	const BOOL worked = UnlockFile(file, offset->LowPart, (DWORD)offset->HighPart, length->LowPart, (DWORD)length->HighPart);
	return finished(result, worked ? STATUS_SUCCESS : GetLastError() == ERROR_NOT_LOCKED ? STATUS_RANGE_NOT_LOCKED : last_status());
}

NATIVE(NTSTATUS) NtCancelSynchronousIoFile(HANDLE thread, const OBJECT_ATTRIBUTES *attributes, IO_STATUS_BLOCK *result)
{
	return finished(result, done(CancelSynchronousIo(thread)));
}

NATIVE(NTSTATUS) NtQueryEaFile(HANDLE file, IO_STATUS_BLOCK *result, void *buffer, ULONG size, BOOLEAN single, void *list, ULONG list_size, ULONG *index,
	BOOLEAN restart)
{
	return finished(result, GetFileType(file) == FILE_TYPE_UNKNOWN ? STATUS_INVALID_HANDLE : STATUS_NO_EAS_ON_FILE);
}

NATIVE(NTSTATUS) NtSetEaFile(HANDLE file, IO_STATUS_BLOCK *result, void *buffer, ULONG size)
{
	return finished(result, GetFileType(file) == FILE_TYPE_UNKNOWN ? STATUS_INVALID_HANDLE : STATUS_EAS_NOT_SUPPORTED);
}

/* A volume's label and limits are the host's. */
NATIVE(NTSTATUS) NtSetVolumeInformationFile(HANDLE file, IO_STATUS_BLOCK *result, void *information, ULONG size, ULONG kind)
{
	return finished(result, STATUS_ACCESS_DENIED);
}
