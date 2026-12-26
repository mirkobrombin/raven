/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: VirtualAlloc2, memory within bounds and on a boundary the caller names. */
#include "ntdll_private.h"

#define SPLIT_PLACEHOLDER 0x00040000
#define GRANULARITY 0x10000

/* The first free place in the process that the requirements allow; NULL when there is none. */
static void *place_within(HANDLE process, const MEM_ADDRESS_REQUIREMENTS *bounds, SIZE_T size)
{
	SYSTEM_INFO system;
	MEMORY_BASIC_INFORMATION region;
	GetSystemInfo(&system);
	const ULONG_PTR step = max(bounds->Alignment, (SIZE_T)GRANULARITY);
	const ULONG_PTR last = (ULONG_PTR)(bounds->HighestEndingAddress ? bounds->HighestEndingAddress : system.lpMaximumApplicationAddress);
	ULONG_PTR at = (ULONG_PTR)(bounds->LowestStartingAddress ? bounds->LowestStartingAddress : system.lpMinimumApplicationAddress);
	while (at <= last && VirtualQueryEx(process, (void *)at, &region, sizeof region)) {
		const ULONG_PTR end = (ULONG_PTR)region.BaseAddress + region.RegionSize;
		const ULONG_PTR start = (at + step - 1) & ~(step - 1);
		if (region.State == MEM_FREE && start >= at && start < end && end - start >= size && last - start >= size - 1)
			return (void *)start;
		if (end <= at)
			break;
		at = end;
	}
	return NULL;
}

/* A node the memory should be on is a wish the system need not follow; placeholders and other attributes are not there. */
NATIVE(void *) VirtualAlloc2(HANDLE process, void *base, SIZE_T size, ULONG type, ULONG protection, MEM_EXTENDED_PARAMETER *parameters, ULONG count)
{
	const MEM_ADDRESS_REQUIREMENTS *bounds = NULL;
	if (!process)
		process = GetCurrentProcess();
	for (ULONG index = 0; index < count; ++index)
		if (parameters[index].Type == MemExtendedParameterAddressRequirements)
			bounds = parameters[index].Pointer;
	if ((type & SPLIT_PLACEHOLDER) || (bounds && (base || (bounds->Alignment & (bounds->Alignment - 1)) || !(type & MEM_RESERVE)))) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return NULL;
	}
	if (!bounds)
		return VirtualAllocEx(process, base, size, type, protection);
	/* Another thread may take a place between the search and the reservation: then the search goes again. */
	for (int attempt = 0; attempt < 16; ++attempt) {
		void *place = place_within(process, bounds, size);
		if (!place)
			break;
		if ((place = VirtualAllocEx(process, place, size, type, protection)))
			return place;
	}
	SetLastError(ERROR_NOT_ENOUGH_MEMORY);
	return NULL;
}

NATIVE(void *) VirtualAlloc2FromApp(HANDLE process, void *base, SIZE_T size, ULONG type, ULONG protection, MEM_EXTENDED_PARAMETER *parameters, ULONG count)
{
	return VirtualAlloc2(process, base, size, type, protection, parameters, count);
}

/* As many blocks of a size as there is room for; how many were made. */
NATIVE(ULONG) RtlMultipleAllocateHeap(HANDLE heap, ULONG flags, SIZE_T size, ULONG count, void **blocks)
{
	ULONG made = 0;
	while (made < count && (blocks[made] = HeapAlloc(heap, flags, size)))
		++made;
	return made;
}

NATIVE(ULONG) RtlMultipleFreeHeap(HANDLE heap, ULONG flags, ULONG count, void **blocks)
{
	ULONG freed = 0;
	while (freed < count && HeapFree(heap, flags, blocks[freed]))
		++freed;
	return freed;
}

#define PAGE 0x1000
#define MEGABYTE 0x100000

/* INITIAL_TEB: a stack from its top down to the lowest page in use, and the start of all that is reserved for it. */
typedef struct {
	void *OldStackBase, *OldStackLimit, *StackBase, *StackLimit, *StackAllocationBase;
} new_stack;

static SIZE_T rounded(SIZE_T size, SIZE_T unit) { return (size + unit - 1) & ~(unit - 1); }

/* Sizes that aren't given are those the program's file names. A guard page lies below what is in use. */
NATIVE(NTSTATUS) RtlCreateUserStack(SIZE_T commit, SIZE_T reserve, ULONG_PTR zero_bits, SIZE_T commit_unit, SIZE_T reserve_unit, new_stack *stack)
{
	const BYTE *const image = (const BYTE *)GetModuleHandleW(NULL);
	const IMAGE_OPTIONAL_HEADER *const wanted = &((const IMAGE_NT_HEADERS *)(image + ((const IMAGE_DOS_HEADER *)image)->e_lfanew))->OptionalHeader;
	DWORD before;
	if (!commit_unit || !reserve_unit)
		return STATUS_INVALID_PARAMETER;
	if (!commit)
		commit = wanted->SizeOfStackCommit;
	if (!reserve)
		reserve = wanted->SizeOfStackReserve;
	if (commit >= reserve)
		reserve = rounded(commit, MEGABYTE);
	commit = rounded(rounded(commit, commit_unit), PAGE);
	reserve = rounded(rounded(reserve, reserve_unit), PAGE);
	BYTE *const base = VirtualAlloc(NULL, reserve, MEM_RESERVE, PAGE_READWRITE);
	if (!base)
		return last_status();
	const SIZE_T used = min(commit + PAGE, reserve);
	BYTE *const lowest = base + reserve - used;
	if (!VirtualAlloc(lowest, used, MEM_COMMIT, PAGE_READWRITE) || !VirtualProtect(lowest, PAGE, PAGE_READWRITE | PAGE_GUARD, &before)) {
		const NTSTATUS status = last_status();
		VirtualFree(base, 0, MEM_RELEASE);
		return status;
	}
	*stack = (new_stack){NULL, NULL, base + reserve, lowest + PAGE, base};
	return STATUS_SUCCESS;
}

NATIVE(void) RtlFreeUserStack(void *base) { VirtualFree(base, 0, MEM_RELEASE); }

NATIVE(NTSTATUS) NtFlushWriteBuffer(void)
{
	MemoryBarrier();
	return STATUS_SUCCESS;
}

static NTSTATUS own_process(HANDLE process)
{
	const DWORD id = GetProcessId(process);
	return !id ? STATUS_INVALID_HANDLE : id != GetCurrentProcessId() ? STATUS_NOT_SUPPORTED : STATUS_SUCCESS;
}

/* The last parameter at fault is what tells the reasons of a refusal apart. */
NATIVE(NTSTATUS) NtGetWriteWatch(HANDLE process, ULONG flags, void *base, SIZE_T size, void **pages, ULONG_PTR *count, ULONG *page)
{
	const NTSTATUS status = own_process(process);
	if (!NT_SUCCESS(status))
		return status;
	if (!count || !page)
		return STATUS_ACCESS_VIOLATION;
	if (flags & ~WRITE_WATCH_FLAG_RESET)
		return STATUS_INVALID_PARAMETER_2;
	if (!size)
		return STATUS_INVALID_PARAMETER_4;
	if (!*count)
		return STATUS_INVALID_PARAMETER_5;
	if (!pages)
		return STATUS_ACCESS_VIOLATION;
	return GetWriteWatch(flags, base, size, pages, count, page) ? STATUS_INVALID_PARAMETER_1 : STATUS_SUCCESS;
}

NATIVE(NTSTATUS) NtResetWriteWatch(HANDLE process, void *base, SIZE_T size)
{
	const NTSTATUS status = own_process(process);
	if (!NT_SUCCESS(status))
		return status;
	return ResetWriteWatch(base, size) ? STATUS_INVALID_PARAMETER_1 : STATUS_SUCCESS;
}

__declspec(dllimport) DWORD WINAPI K32GetMappedFileNameW(HANDLE process, void *address, WCHAR *name, DWORD room);

/* Two views count as the same when they are one, or when both are of the same program's file mapped as a program. */
NATIVE(NTSTATUS) NtAreMappedFilesTheSame(void *first, void *second)
{
	void *const addresses[] = {first, second};
	MEMORY_BASIC_INFORMATION places[2];
	WCHAR names[2][MAX_PATH];
	for (int index = 0; index < 2; ++index)
		if (!VirtualQuery(addresses[index], &places[index], sizeof places[index]) || places[index].State == MEM_FREE)
			return STATUS_INVALID_ADDRESS;
	if (places[0].AllocationBase == places[1].AllocationBase)
		return STATUS_SUCCESS;
	for (int index = 0; index < 2; ++index)
		if (places[index].Type == MEM_PRIVATE || !K32GetMappedFileNameW(GetCurrentProcess(), addresses[index], names[index], MAX_PATH))
			return STATUS_CONFLICTING_ADDRESSES;
	return places[0].Type == MEM_IMAGE && places[1].Type == MEM_IMAGE && !lstrcmpiW(names[0], names[1]) ? STATUS_SUCCESS : STATUS_NOT_SAME_DEVICE;
}
