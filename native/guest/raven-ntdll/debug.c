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
