/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: what a program asks about the modules and heaps of a process, through the buffer the debugging calls share. */
#include "ntdll_private.h"
#include <tlhelp32.h>

enum { ASK_MODULES = 1, ASK_HEAPS = 4 };

typedef struct {
	HANDLE Section;
	void *MappedBase, *ImageBase;
	ULONG ImageSize, Flags;
	USHORT LoadOrderIndex, InitOrderIndex, LoadCount, OffsetToFileName;
	char FullPathName[256];
} MODULE_ENTRY;

typedef struct {
	ULONG NumberOfModules;
	MODULE_ENTRY Modules[1];
} MODULE_LIST;

typedef struct {
	void *BaseAddress;
	ULONG Flags;
	USHORT EntryOverhead, CreatorBackTraceIndex;
	SIZE_T BytesAllocated, BytesCommitted;
	ULONG NumberOfTags, NumberOfEntries, NumberOfPseudoTags, PseudoTagGranularity, Reserved[5];
	void *Tags, *Entries;
} HEAP_DETAILS;

typedef struct {
	ULONG NumberOfHeaps;
	HEAP_DETAILS Heaps[1];
} HEAP_LIST;

/* RTL_DEBUG_INFORMATION: the parts point into the buffer itself, which starts with this. */
typedef struct {
	HANDLE SectionHandleClient;
	void *ViewBaseClient, *ViewBaseTarget;
	ULONG_PTR ViewBaseDelta;
	HANDLE EventPairClient, EventPairTarget, TargetProcessId, TargetThreadHandle;
	ULONG Flags;
	SIZE_T OffsetFree, CommitSize, ViewSize;
	MODULE_LIST *Modules;
	void *BackTraces;
	HEAP_LIST *Heaps;
	void *Locks, *SpecificHeap;
	HANDLE TargetProcessHandle;
	void *Reserved[6];
} DEBUG_INFORMATION;

NATIVE(DEBUG_INFORMATION *) RtlCreateQueryDebugBuffer(ULONG size, BOOLEAN event_pair)
{
	const SIZE_T whole = size ? max(size, sizeof(DEBUG_INFORMATION)) : 0x400000;
	DEBUG_INFORMATION *const buffer = VirtualAlloc(NULL, whole, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
	if (!buffer)
		return NULL;
	buffer->ViewBaseClient = buffer->ViewBaseTarget = buffer;
	buffer->OffsetFree = sizeof *buffer;
	buffer->CommitSize = buffer->ViewSize = whole;
	return buffer;
}

NATIVE(NTSTATUS) RtlDestroyQueryDebugBuffer(DEBUG_INFORMATION *buffer)
{
	return done(buffer && VirtualFree(buffer, 0, MEM_RELEASE));
}

/* A part of the buffer that no other uses; NULL when it is full. */
static void *take(DEBUG_INFORMATION *buffer, SIZE_T size)
{
	const SIZE_T start = (buffer->OffsetFree + 15) & ~(SIZE_T)15;
	if (start > buffer->ViewSize || size > buffer->ViewSize - start)
		return NULL;
	buffer->OffsetFree = start + size;
	return ZeroMemory((BYTE *)buffer + start, size), (BYTE *)buffer + start;
}

static NTSTATUS list_modules(DWORD process, DEBUG_INFORMATION *buffer)
{
	const HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, process);
	MODULEENTRY32W about = {sizeof about};
	ULONG count = 0;
	if (list == INVALID_HANDLE_VALUE)
		return last_status();
	for (BOOL more = Module32FirstW(list, &about); more; more = Module32NextW(list, &about))
		++count;
	MODULE_LIST *const modules = take(buffer, offsetof(MODULE_LIST, Modules) + count * sizeof(MODULE_ENTRY));
	if (modules) {
		about.dwSize = sizeof about;
		for (BOOL more = Module32FirstW(list, &about); more && modules->NumberOfModules < count; more = Module32NextW(list, &about)) {
			MODULE_ENTRY *const entry = &modules->Modules[modules->NumberOfModules];
			entry->MappedBase = entry->ImageBase = about.modBaseAddr;
			entry->ImageSize = about.modBaseSize;
			entry->LoadOrderIndex = entry->InitOrderIndex = (USHORT)modules->NumberOfModules++;
			entry->LoadCount = 1;
			WideCharToMultiByte(CP_ACP, 0, about.szExePath, -1, entry->FullPathName, sizeof entry->FullPathName - 1, NULL, NULL);
			for (USHORT index = 0; entry->FullPathName[index]; ++index)
				if (entry->FullPathName[index] == '\\')
					entry->OffsetToFileName = index + 1;
		}
		buffer->Modules = modules;
	}
	CloseHandle(list);
	return modules ? STATUS_SUCCESS : STATUS_NO_MEMORY;
}

/* The heaps of the program itself, each one that grows; those of another process are not looked into. */
static NTSTATUS list_heaps(DWORD process, DEBUG_INFORMATION *buffer)
{
	HANDLE heaps[64];
	const DWORD count = process == GetCurrentProcessId() ? min(GetProcessHeaps(ARRAYSIZE(heaps), heaps), ARRAYSIZE(heaps)) : 0;
	HEAP_LIST *const list = take(buffer, offsetof(HEAP_LIST, Heaps) + max(count, 1) * sizeof(HEAP_DETAILS));
	if (!list)
		return STATUS_NO_MEMORY;
	for (DWORD index = 0; index < count; ++index) {
		list->Heaps[index].BaseAddress = heaps[index];
		list->Heaps[index].Flags = HEAP_GROWABLE;
		list->Heaps[index].EntryOverhead = 2 * sizeof(void *);
	}
	list->NumberOfHeaps = count;
	buffer->Heaps = list;
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlQueryProcessDebugInformation(HANDLE process, ULONG asked, DEBUG_INFORMATION *buffer)
{
	const DWORD id = (DWORD)(ULONG_PTR)process;
	NTSTATUS status = STATUS_SUCCESS;
	if (!buffer)
		return STATUS_INVALID_PARAMETER;
	const HANDLE target = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
	if (!target)
		return STATUS_INVALID_CID;
	CloseHandle(target);
	buffer->TargetProcessId = process;
	buffer->Flags = asked;
	buffer->OffsetFree = sizeof *buffer;
	buffer->Modules = NULL;
	buffer->Heaps = NULL;
	if (asked & ASK_MODULES)
		status = list_modules(id, buffer);
	if (NT_SUCCESS(status) && (asked & ASK_HEAPS))
		status = list_heaps(id, buffer);
	return status;
}
