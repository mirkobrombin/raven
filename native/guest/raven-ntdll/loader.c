/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: the loader's calls, and what the headers and resources of a loaded image say. */
#include "ntdll_private.h"

typedef struct {
	LIST_ENTRY InLoadOrderLinks, InMemoryOrderLinks, InInitializationOrderLinks;
	void *DllBase, *EntryPoint;
	ULONG SizeOfImage;
	UNICODE_STRING FullDllName, BaseDllName;
} LDR_ENTRY;

typedef struct {
	ULONG Length;
	BOOLEAN Initialized;
	HANDLE SsHandle;
	LIST_ENTRY InLoadOrderModuleList;
} LDR_LISTS;

typedef struct {
	BYTE flags[4];
	HANDLE Mutant;
	void *ImageBaseAddress;
	LDR_LISTS *Ldr;
} PEB_START;

NATIVE(void *) RtlGetCurrentPeb(void);
NATIVE(NTSTATUS) RtlUnicodeStringToInteger(const UNICODE_STRING *text, ULONG base, ULONG *value);

NATIVE(NTSTATUS) LdrLoadDll(const WCHAR *folders, ULONG *characteristics, const UNICODE_STRING *name, HMODULE *module)
{
	WCHAR *path = copy_counted(name);
	/* The first parameter is a search path, or since Windows 8 the flags of LoadLibraryEx with their lowest bit set. */
	const ULONG_PTR flags = (ULONG_PTR)folders;
	if (!path)
		return STATUS_NO_MEMORY;
	const DWORD load = flags & 1 && flags < 0x10000 ? (DWORD)flags & ~1U : 0;
	*module = LoadLibraryExW(path, NULL, load | (characteristics && (*characteristics & 2) ? DONT_RESOLVE_DLL_REFERENCES : 0));
	const NTSTATUS status = done(*module != NULL);
	release(path);
	return status;
}

NATIVE(NTSTATUS) LdrUnloadDll(HMODULE module) { return done(FreeLibrary(module)); }
NATIVE(NTSTATUS) LdrDisableThreadCalloutsForDll(HMODULE module) { return done(DisableThreadLibraryCalls(module)); }

#define HANDLE_UNCHANGED 1
#define HANDLE_PIN 2

NATIVE(NTSTATUS) LdrGetDllHandleEx(ULONG flags, const WCHAR *folders, ULONG *characteristics, const UNICODE_STRING *name, HMODULE *module)
{
	if (flags & ~(HANDLE_UNCHANGED | HANDLE_PIN))
		return STATUS_INVALID_PARAMETER;
	WCHAR *path = copy_counted(name);
	if (!path)
		return STATUS_NO_MEMORY;
	const DWORD how = (flags & HANDLE_UNCHANGED ? GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT : 0) | (flags & HANDLE_PIN ? GET_MODULE_HANDLE_EX_FLAG_PIN : 0);
	HMODULE found = NULL;
	const BOOL worked = GetModuleHandleExW(how, path, &found);
	release(path);
	if (module)
		*module = found;
	return worked ? STATUS_SUCCESS : STATUS_DLL_NOT_FOUND;
}

NATIVE(NTSTATUS) LdrGetDllHandle(const WCHAR *folders, ULONG *characteristics, const UNICODE_STRING *name, HMODULE *module)
{
	return LdrGetDllHandleEx(HANDLE_UNCHANGED, folders, characteristics, name, module);
}

NATIVE(NTSTATUS) LdrAddRefDll(ULONG flags, HMODULE module)
{
	HMODULE same;
	if (flags & ~1U)
		return STATUS_INVALID_PARAMETER;
	return done(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | (flags ? GET_MODULE_HANDLE_EX_FLAG_PIN : 0), (const WCHAR *)module, &same));
}

NATIVE(NTSTATUS) LdrGetProcedureAddress(HMODULE module, const ANSI_STRING *name, ULONG ordinal, void **address)
{
	char *copy = NULL;
	if (name && name->Buffer) {
		if (!(copy = allocate(name->Length + 1)))
			return STATUS_NO_MEMORY;
		CopyMemory(copy, name->Buffer, name->Length);
	}
	*address = (void *)GetProcAddress(module, copy ? copy : (const char *)(ULONG_PTR)LOWORD(ordinal));
	release(copy);
	return *address ? STATUS_SUCCESS : name ? STATUS_ENTRYPOINT_NOT_FOUND : STATUS_ORDINAL_NOT_FOUND;
}

NATIVE(NTSTATUS) LdrGetDllFullName(HMODULE module, UNICODE_STRING *name)
{
	const ULONG room = name->MaximumLength / sizeof(WCHAR);
	const DWORD count = GetModuleFileNameW(module, name->Buffer, room);
	if (!count)
		return room ? STATUS_DLL_NOT_FOUND : STATUS_BUFFER_TOO_SMALL;
	name->Length = (USHORT)(count * sizeof(WCHAR));
	return count == room && GetLastError() == ERROR_INSUFFICIENT_BUFFER ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
}

NATIVE(NTSTATUS) LdrSetDllDirectory(const UNICODE_STRING *folder)
{
	WCHAR *copy = folder->Buffer ? copy_counted(folder) : NULL;
	const NTSTATUS status = folder->Buffer && !copy ? STATUS_NO_MEMORY : done(SetDllDirectoryW(copy));
	release(copy);
	return status;
}

NATIVE(NTSTATUS) LdrGetDllDirectory(UNICODE_STRING *folder)
{
	const DWORD count = GetDllDirectoryW(folder->MaximumLength / sizeof(WCHAR), folder->Buffer);
	const BOOL small = count * sizeof(WCHAR) >= folder->MaximumLength;
	folder->Length = (USHORT)(count * sizeof(WCHAR));
	return small ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
}

NATIVE(NTSTATUS) LdrAddDllDirectory(const UNICODE_STRING *folder, void **cookie)
{
	WCHAR *copy = copy_counted(folder);
	if (!copy)
		return STATUS_NO_MEMORY;
	*cookie = (void *)AddDllDirectory(copy);
	const NTSTATUS status = done(*cookie != NULL);
	release(copy);
	return status;
}

NATIVE(NTSTATUS) LdrRemoveDllDirectory(void *cookie) { return done(RemoveDllDirectory((DLL_DIRECTORY_COOKIE)cookie)); }
NATIVE(NTSTATUS) LdrSetDefaultDllDirectories(ULONG flags) { return done(SetDefaultDllDirectories(flags)); }

NATIVE(NTSTATUS) LdrFindEntryForAddress(const void *address, LDR_ENTRY **entry)
{
	const LIST_ENTRY *head = &((PEB_START *)RtlGetCurrentPeb())->Ldr->InLoadOrderModuleList;
	for (LIST_ENTRY *at = head->Flink; at != head; at = at->Flink) {
		LDR_ENTRY *module = CONTAINING_RECORD(at, LDR_ENTRY, InLoadOrderLinks);
		if ((const BYTE *)address >= (const BYTE *)module->DllBase && (const BYTE *)address < (const BYTE *)module->DllBase + module->SizeOfImage) {
			*entry = module;
			return STATUS_SUCCESS;
		}
	}
	return STATUS_NO_MORE_ENTRIES;
}

NATIVE(NTSTATUS) LdrEnumerateLoadedModules(void *reserved, void (NTAPI *routine)(const LDR_ENTRY *, void *, BOOLEAN *), void *context)
{
	BOOLEAN stop = FALSE;
	if (reserved || !routine)
		return STATUS_INVALID_PARAMETER;
	const LIST_ENTRY *head = &((PEB_START *)RtlGetCurrentPeb())->Ldr->InLoadOrderModuleList;
	for (LIST_ENTRY *at = head->Flink; at != head && !stop; at = at->Flink)
		routine(CONTAINING_RECORD(at, LDR_ENTRY, InLoadOrderLinks), context, &stop);
	return STATUS_SUCCESS;
}
