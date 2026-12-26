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

/* What the loader of delayed imports calls when one is missing: it says so with the exception programs expect of a delayed import, the
 * library or the function being the one not found. */
NATIVE(void *) DelayLoadFailureHook(const char *library, const char *function)
{
	enum { MODULE_MISSING = 0xc06d007e, FUNCTION_MISSING = 0xc06d007f };
	const ULONG_PTR arguments[] = {(ULONG_PTR)library, (ULONG_PTR)function};
	RaiseException(GetModuleHandleA(library) ? FUNCTION_MISSING : MODULE_MISSING, EXCEPTION_NONCONTINUABLE, ARRAYSIZE(arguments), arguments);
	return NULL;
}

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

NATIVE(NTSTATUS) LdrQueryImageFileExecutionOptions(const UNICODE_STRING *image, const WCHAR *value, ULONG type, void *data, ULONG size, ULONG *used)
{
	WCHAR key[MAX_PATH] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options\\";
	const int before = lstrlenW(key);
	int start = image->Length / sizeof(WCHAR), length;
	DWORD kind, count = 0;
	HKEY options;
	/* The options are kept under the program's file name without its folder. */
	while (start && image->Buffer[start - 1] != '\\')
		--start;
	length = image->Length / sizeof(WCHAR) - start;
	if (before + length >= MAX_PATH)
		return STATUS_NAME_TOO_LONG;
	CopyMemory(key + before, image->Buffer + start, length * sizeof(WCHAR));
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, KEY_QUERY_VALUE, &options))
		return STATUS_OBJECT_NAME_NOT_FOUND;
	NTSTATUS status = RegQueryValueExW(options, value, NULL, &kind, NULL, &count) ? STATUS_OBJECT_NAME_NOT_FOUND : STATUS_SUCCESS;
	if (NT_SUCCESS(status) && kind != REG_SZ && kind != type)
		status = STATUS_OBJECT_TYPE_MISMATCH;
	if (NT_SUCCESS(status) && kind == REG_SZ && type == REG_DWORD) {
		/* A number written as text is read as one. */
		WCHAR text[24] = L"";
		UNICODE_STRING counted;
		DWORD room = sizeof text - sizeof(WCHAR);
		count = sizeof(ULONG);
		if (size < count)
			status = STATUS_BUFFER_OVERFLOW;
		else if (RegQueryValueExW(options, value, NULL, NULL, (BYTE *)text, &room))
			status = STATUS_OBJECT_TYPE_MISMATCH;
		else {
			RtlInitUnicodeStringEx(&counted, text);
			status = RtlUnicodeStringToInteger(&counted, 0, data);
		}
	} else if (NT_SUCCESS(status)) {
		DWORD room = size;
		status = count > size ? STATUS_BUFFER_OVERFLOW : status_of((DWORD)RegQueryValueExW(options, value, NULL, NULL, data, &room));
	}
	RegCloseKey(options);
	if (used)
		*used = count;
	return status;
}

static IMAGE_NT_HEADERS *headers_of(const void *module)
{
	const IMAGE_DOS_HEADER *dos = module;
	IMAGE_NT_HEADERS *headers = (IMAGE_NT_HEADERS *)((BYTE *)module + dos->e_lfanew);
	return dos->e_magic == IMAGE_DOS_SIGNATURE && headers->Signature == IMAGE_NT_SIGNATURE ? headers : NULL;
}

NATIVE(IMAGE_SECTION_HEADER *) RtlImageRvaToSection(const IMAGE_NT_HEADERS *headers, HMODULE module, DWORD rva)
{
	IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(headers);
	for (WORD index = 0; index < headers->FileHeader.NumberOfSections; ++index, ++section)
		if (rva >= section->VirtualAddress && rva < section->VirtualAddress + max(section->SizeOfRawData, section->Misc.VirtualSize))
			return section;
	return NULL;
}

NATIVE(void *) RtlImageRvaToVa(const IMAGE_NT_HEADERS *headers, HMODULE module, DWORD rva, IMAGE_SECTION_HEADER **last)
{
	IMAGE_SECTION_HEADER *section = last ? *last : NULL;
	if (!section || rva < section->VirtualAddress || rva >= section->VirtualAddress + section->SizeOfRawData)
		section = RtlImageRvaToSection(headers, module, rva);
	if (!section)
		return NULL;
	if (last)
		*last = section;
	return (BYTE *)module + section->PointerToRawData + (rva - section->VirtualAddress);
}

/* A module handle whose lowest bits are set is a file mapped as data. */
NATIVE(void *) RtlImageDirectoryEntryToData(HMODULE module, BOOLEAN image, WORD directory, ULONG *size)
{
	if ((ULONG_PTR)module & 3) {
		module = (HMODULE)((ULONG_PTR)module & ~(ULONG_PTR)3);
		image = FALSE;
	}
	const IMAGE_NT_HEADERS *headers = headers_of(module);
	const IMAGE_DATA_DIRECTORY *entries;
	DWORD count, header_size;
	if (!headers)
		return NULL;
	if (headers->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
		const IMAGE_OPTIONAL_HEADER64 *optional = (const IMAGE_OPTIONAL_HEADER64 *)&headers->OptionalHeader;
		entries = optional->DataDirectory;
		count = optional->NumberOfRvaAndSizes;
		header_size = optional->SizeOfHeaders;
	} else {
		const IMAGE_OPTIONAL_HEADER32 *optional = (const IMAGE_OPTIONAL_HEADER32 *)&headers->OptionalHeader;
		entries = optional->DataDirectory;
		count = optional->NumberOfRvaAndSizes;
		header_size = optional->SizeOfHeaders;
	}
	if (directory >= count || !entries[directory].VirtualAddress)
		return NULL;
	*size = entries[directory].Size;
	if (image || entries[directory].VirtualAddress < header_size)
		return (BYTE *)module + entries[directory].VirtualAddress;
	return RtlImageRvaToVa(headers, module, entries[directory].VirtualAddress, NULL);
}

NATIVE(void *) RtlFindExportedRoutineByName(HMODULE module, const char *name)
{
	return (void *)GetProcAddress(module, name);
}

/* What names a resource, from the type down to the language; `level` says how many of them are given. */
typedef struct {
	ULONG_PTR Type, Name, Language;
} LDR_RESOURCE_INFO;

NATIVE(NTSTATUS) LdrFindResource_U(HMODULE module, const LDR_RESOURCE_INFO *info, ULONG level, const IMAGE_RESOURCE_DATA_ENTRY **entry)
{
	if (level < 2 || level > 3)
		return STATUS_INVALID_PARAMETER;
	const HRSRC found = level == 3 ? FindResourceExW(module, (const WCHAR *)info->Type, (const WCHAR *)info->Name, (WORD)info->Language) :
		FindResourceW(module, (const WCHAR *)info->Name, (const WCHAR *)info->Type);
	*entry = (const IMAGE_RESOURCE_DATA_ENTRY *)found;
	return done(found != NULL);
}

NATIVE(NTSTATUS) LdrAccessResource(HMODULE module, const IMAGE_RESOURCE_DATA_ENTRY *entry, void **data, ULONG *size)
{
	const HGLOBAL loaded = LoadResource(module, (HRSRC)entry);
	if (!loaded)
		return last_status();
	if (data)
		*data = LockResource(loaded);
	if (size)
		*size = SizeofResource(module, (HRSRC)entry);
	return STATUS_SUCCESS;
}

/* The message of an identifier in a module's message table: blocks of consecutive identifiers, each entry its size, flags and text. */
NATIVE(NTSTATUS) RtlFindMessage(HMODULE module, ULONG type, ULONG language, ULONG identifier, const MESSAGE_RESOURCE_ENTRY **entry)
{
	const HRSRC found = FindResourceExW(module, (const WCHAR *)(ULONG_PTR)type, MAKEINTRESOURCEW(1), (WORD)language);
	const MESSAGE_RESOURCE_DATA *table = found ? LockResource(LoadResource(module, found)) : NULL;
	if (!table)
		return STATUS_MESSAGE_NOT_FOUND;
	for (DWORD index = 0; index < table->NumberOfBlocks; ++index) {
		const MESSAGE_RESOURCE_BLOCK *block = &table->Blocks[index];
		if (identifier < block->LowId || identifier > block->HighId)
			continue;
		const BYTE *at = (const BYTE *)table + block->OffsetToEntries;
		for (ULONG skip = identifier - block->LowId; skip; --skip)
			at += ((const MESSAGE_RESOURCE_ENTRY *)at)->Length;
		*entry = (const MESSAGE_RESOURCE_ENTRY *)at;
		return STATUS_SUCCESS;
	}
	return STATUS_MESSAGE_NOT_FOUND;
}

/* The relocations of one page, each a kind in its upper four bits and an offset below; the next block follows them. */
NATIVE(IMAGE_BASE_RELOCATION *) LdrProcessRelocationBlock(void *page, UINT count, USHORT *relocations, INT_PTR delta)
{
	for (; count; --count, ++relocations) {
		void *place = (BYTE *)page + (*relocations & 0xfff);
		switch (*relocations >> 12) {
		case IMAGE_REL_BASED_ABSOLUTE: break;
		case IMAGE_REL_BASED_HIGH: *(USHORT *)place += HIWORD(delta); break;
		case IMAGE_REL_BASED_LOW: *(USHORT *)place += LOWORD(delta); break;
		case IMAGE_REL_BASED_HIGHLOW: *(ULONG *)place += (ULONG)delta; break;
#ifdef _WIN64
		case IMAGE_REL_BASED_DIR64: *(INT_PTR *)place += delta; break;
#endif
		default: return NULL;
		}
	}
	return (IMAGE_BASE_RELOCATION *)relocations;
}

#define HEADER_ANY_SIZE 1
#define HEADER_FLAGS 3

/* The headers of a mapped program. Unless the caller says that its size isn't known, they have to lie within it. */
NATIVE(NTSTATUS) RtlImageNtHeaderEx(ULONG flags, void *base, ULONGLONG size, IMAGE_NT_HEADERS **headers)
{
	if (!headers)
		return STATUS_INVALID_PARAMETER;
	*headers = NULL;
	if (flags & ~HEADER_FLAGS || !base || base == (void *)-1)
		return STATUS_INVALID_PARAMETER;
	const BOOL bounded = !(flags & HEADER_ANY_SIZE);
	const IMAGE_DOS_HEADER *const dos = base;
	if ((bounded && size < sizeof *dos) || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0)
		return STATUS_INVALID_IMAGE_FORMAT;
	if (bounded && (ULONGLONG)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS) > size)
		return STATUS_INVALID_IMAGE_FORMAT;
	IMAGE_NT_HEADERS *const found = (IMAGE_NT_HEADERS *)((BYTE *)base + dos->e_lfanew);
	if (found->Signature != IMAGE_NT_SIGNATURE)
		return STATUS_INVALID_IMAGE_FORMAT;
	*headers = found;
	return STATUS_SUCCESS;
}

/* Where the file of a program, as it lies in memory, has the bytes of an address. */
NATIVE(void *) RtlAddressInSectionTable(const IMAGE_NT_HEADERS *headers, HMODULE file, DWORD address)
{
	return RtlImageRvaToVa(headers, file, address, NULL);
}

/* The name of a set of functions, without an extension. */
NATIVE(NTSTATUS) RtlIsApiSetImplemented(const char *name)
{
	const int length = name ? lstrlenA(name) : 0;
	if (length < 4 || (CompareStringA(LOCALE_INVARIANT, NORM_IGNORECASE, name, 4, "api-", 4) != CSTR_EQUAL &&
		CompareStringA(LOCALE_INVARIANT, NORM_IGNORECASE, name, 4, "ext-", 4) != CSTR_EQUAL))
		return STATUS_INVALID_PARAMETER;
	NTSTATUS (NTAPI *const is_there)(const UNICODE_STRING *name, BOOLEAN *there) = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "ApiSetQueryApiSetPresence");
	WCHAR wide[MAX_PATH];
	UNICODE_STRING text = {(USHORT)(length * sizeof(WCHAR)), (USHORT)(length * sizeof(WCHAR)), wide};
	BOOLEAN there = FALSE;
	if (length > ARRAYSIZE(wide))
		return STATUS_NOT_FOUND;
	for (int at = 0; at < length; ++at) {
		if (name[at] == '.')
			return STATUS_INVALID_PARAMETER;
		wide[at] = (BYTE)name[at];
	}
	return is_there && NT_SUCCESS(is_there(&text, &there)) && there ? STATUS_SUCCESS : STATUS_NOT_FOUND;
}
