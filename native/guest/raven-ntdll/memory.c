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
