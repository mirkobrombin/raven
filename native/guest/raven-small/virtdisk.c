/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* virtdisk.dll: disks kept in files, on a machine that has no driver for them. Files and volumes depend on no such disk, and a file asked to be
   one is refused with the error for a format nobody provides. */
#define _INC_VIRTDISK
#include <windows.h>

#define EXPORT __declspec(dllexport)
#define NO_PROVIDER ((DWORD)0xC03A0014)

typedef struct {
	DWORD device;
	GUID vendor;
} storage_type;

EXPORT DWORD WINAPI OpenVirtualDisk(storage_type *type, PCWSTR path, int access, int flags, void *parameters, PHANDLE out)
{
	if (!type || !path || !out)
		return ERROR_INVALID_PARAMETER;
	*out = NULL;
	if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
		return GetLastError();
	return NO_PROVIDER;
}

EXPORT DWORD WINAPI CreateVirtualDisk(storage_type *type, PCWSTR path, int access, void *descriptor, int flags, ULONG own, void *parameters,
	LPOVERLAPPED overlapped, PHANDLE out)
{
	if (!type || !path || !parameters || !out)
		return ERROR_INVALID_PARAMETER;
	*out = NULL;
	return NO_PROVIDER;
}

/* The answer begins with its version, which the program sets, and the number of disks, none here. */
EXPORT DWORD WINAPI GetStorageDependencyInformation(HANDLE object, int flags, ULONG size, DWORD *information, PULONG used)
{
	if (used)
		*used = 2 * sizeof(DWORD);
	if (!information || size < 2 * sizeof(DWORD))
		return ERROR_INSUFFICIENT_BUFFER;
	if (*information < 1 || *information > 2)
		return ERROR_INVALID_PARAMETER;
	information[1] = 0;
	return ERROR_SUCCESS;
}

EXPORT DWORD WINAPI GetAllAttachedVirtualDiskPhysicalPaths(PULONG size, PWSTR paths)
{
	if (!size)
		return ERROR_INVALID_PARAMETER;
	if (!paths || *size < sizeof(WCHAR)) {
		*size = sizeof(WCHAR);
		return ERROR_INSUFFICIENT_BUFFER;
	}
	*paths = 0;
	*size = sizeof(WCHAR);
	return ERROR_SUCCESS;
}

/* No disk was opened, so there is no handle to one. */
#define ON_DISK(name, ...) EXPORT DWORD WINAPI name(HANDLE disk, __VA_ARGS__) { return ERROR_INVALID_HANDLE; }
ON_DISK(AttachVirtualDisk, void *descriptor, int flags, ULONG own, void *parameters, LPOVERLAPPED overlapped)
ON_DISK(DetachVirtualDisk, int flags, ULONG own)
ON_DISK(CompactVirtualDisk, int flags, void *parameters, LPOVERLAPPED overlapped)
ON_DISK(ExpandVirtualDisk, int flags, void *parameters, LPOVERLAPPED overlapped)
ON_DISK(ResizeVirtualDisk, int flags, void *parameters, LPOVERLAPPED overlapped)
ON_DISK(MergeVirtualDisk, int flags, void *parameters, LPOVERLAPPED overlapped)
ON_DISK(MirrorVirtualDisk, int flags, void *parameters, LPOVERLAPPED overlapped)
ON_DISK(GetVirtualDiskInformation, PULONG size, void *information, PULONG used)
ON_DISK(SetVirtualDiskInformation, void *information)
ON_DISK(GetVirtualDiskOperationProgress, LPOVERLAPPED overlapped, void *progress)
ON_DISK(GetVirtualDiskPhysicalPath, PULONG size, PWSTR path)
ON_DISK(AddVirtualDiskParent, PCWSTR path)
ON_DISK(DeleteVirtualDiskMetadata, GUID *item)
ON_DISK(EnumerateVirtualDiskMetadata, PULONG count, GUID *items)
ON_DISK(GetVirtualDiskMetadata, GUID *item, PULONG size, void *data)
ON_DISK(SetVirtualDiskMetadata, GUID *item, ULONG size, void *data)
ON_DISK(ApplySnapshotVhdSet, void *parameters, int flags)
ON_DISK(DeleteSnapshotVhdSet, void *parameters, int flags)
ON_DISK(TakeSnapshotVhdSet, void *parameters, int flags)
ON_DISK(ModifyVhdSet, void *parameters, int flags)
ON_DISK(QueryChangesVirtualDisk, PCWSTR tracking, ULONG64 offset, ULONG64 length, int flags, void *ranges, PULONG count, ULONG64 *processed)
EXPORT DWORD WINAPI BreakMirrorVirtualDisk(HANDLE disk) { return ERROR_INVALID_HANDLE; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) { return TRUE; }
