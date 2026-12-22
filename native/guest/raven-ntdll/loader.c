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
