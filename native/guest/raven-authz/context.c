/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The resource managers and client contexts of authz.dll: who a client is, from a token, from an account or from another context. */
#include "authz.h"

BOOL fail(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

void *allocate(SIZE_T size)
{
	void *const memory = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);

	if (!memory)
		SetLastError(ERROR_NOT_ENOUGH_MEMORY);
	return memory;
}

void release(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

PSID copy_sid(PSID sid)
{
	const DWORD size = GetLengthSid(sid);
	PSID copy = allocate(size);

	if (copy)
		CopySid(size, copy, sid);
	return copy;
}

static void free_sids(struct sids *list)
{
	while (list->count)
		release(list->items[--list->count].Sid);
	release(list->items);
	list->items = NULL;
}

static BOOL add_sids(struct sids *list, const SID_AND_ATTRIBUTES *more, DWORD count)
{
	SID_AND_ATTRIBUTES *items;
	DWORD index;

	if (!count)
		return TRUE;
	items = allocate((list->count + count) * sizeof *items);
	if (!items)
		return FALSE;
	for (index = 0; index < list->count; ++index)
		items[index] = list->items[index];
	release(list->items);
	list->items = items;
	for (index = 0; index < count; ++index) {
		if (!more[index].Sid || !IsValidSid(more[index].Sid))
			return fail(ERROR_INVALID_SID);
		items[list->count].Sid = copy_sid(more[index].Sid);
		if (!items[list->count].Sid)
			return FALSE;
		items[list->count++].Attributes = more[index].Attributes;
	}
	return TRUE;
}

/* ---- resource managers ---- */

EXPORT BOOL WINAPI AuthzInitializeResourceManager(DWORD flags, PFN_AUTHZ_DYNAMIC_ACCESS_CHECK check, PFN_AUTHZ_COMPUTE_DYNAMIC_GROUPS compute,
	PFN_AUTHZ_FREE_DYNAMIC_GROUPS free_groups, PCWSTR name, PAUTHZ_RESOURCE_MANAGER_HANDLE out)
{
	struct manager *made;

	if (!out || flags & ~AUTHZ_VALID_RM_INIT_FLAGS || (compute && !free_groups))
		return fail(ERROR_INVALID_PARAMETER);
	made = allocate(sizeof *made);
	if (!made)
		return FALSE;
	made->check = check;
	made->compute = compute;
	made->release = free_groups;
	*out = (AUTHZ_RESOURCE_MANAGER_HANDLE)made;
	return TRUE;
}
