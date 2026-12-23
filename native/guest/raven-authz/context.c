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

/* There are no central access policies to ask the program about, so its functions for them are never called. */
EXPORT BOOL WINAPI AuthzInitializeResourceManagerEx(DWORD flags, PAUTHZ_INIT_INFO info, PAUTHZ_RESOURCE_MANAGER_HANDLE out)
{
	if (!info)
		return AuthzInitializeResourceManager(flags, NULL, NULL, NULL, NULL, out);
	if (info->version != AUTHZ_INIT_INFO_VERSION_V1)
		return fail(ERROR_INVALID_PARAMETER);
	return AuthzInitializeResourceManager(flags, info->pfnDynamicAccessCheck, info->pfnComputeDynamicGroups, info->pfnFreeDynamicGroups,
		info->szResourceManagerName, out);
}

EXPORT BOOL WINAPI AuthzInitializeRemoteResourceManager(PAUTHZ_RPC_INIT_INFO_CLIENT info, PAUTHZ_RESOURCE_MANAGER_HANDLE out)
{
	return fail(info && out ? RPC_S_SERVER_UNAVAILABLE : ERROR_INVALID_PARAMETER);
}

EXPORT BOOL WINAPI AuthzFreeResourceManager(AUTHZ_RESOURCE_MANAGER_HANDLE manager)
{
	if (!manager)
		return fail(ERROR_INVALID_PARAMETER);
	release(manager);
	return TRUE;
}

/* ---- clients ---- */

static void free_client(struct client *client)
{
	const DWORD error = GetLastError();

	free_sids(&client->groups);
	free_sids(&client->restricted);
	release(client->user);
	release(client->privileges);
	release(client);
	SetLastError(error);
}

static void *token_information(HANDLE token, TOKEN_INFORMATION_CLASS kind, DWORD *size)
{
	void *data;

	*size = 0;
	GetTokenInformation(token, kind, NULL, 0, size);
	if (!*size)
		return NULL;
	data = allocate(*size);
	if (data && !GetTokenInformation(token, kind, data, *size, size)) {
		release(data);
		data = NULL;
	}
	return data;
}

/* Gives a client the groups its program works out for it, and hands it out. */
static BOOL finish(struct client *client, void *argument, PAUTHZ_CLIENT_CONTEXT_HANDLE out)
{
	struct manager *const manager = client->manager;
	SID_AND_ATTRIBUTES *groups = NULL, *restricted = NULL;
	DWORD count = 0, restricted_count = 0;
	BOOL done;

	if (manager->compute) {
		if (!manager->compute((AUTHZ_CLIENT_CONTEXT_HANDLE)client, argument, &groups, &count, &restricted, &restricted_count)) {
			free_client(client);
			return FALSE;
		}
		done = add_sids(&client->groups, groups, count) && add_sids(&client->restricted, restricted, restricted_count);
		if (groups)
			manager->release(groups);
		if (restricted)
			manager->release(restricted);
		if (!done) {
			free_client(client);
			return FALSE;
		}
	}
	*out = (AUTHZ_CLIENT_CONTEXT_HANDLE)client;
	return TRUE;
}

static struct client *new_client(struct manager *manager, PSID user, const LARGE_INTEGER *expiration, LUID identifier)
{
	struct client *const client = allocate(sizeof *client);

	if (!client)
		return NULL;
	client->manager = manager;
	client->identifier = identifier;
	/* Without a time of its own a context never expires. */
	client->expiration.QuadPart = expiration ? expiration->QuadPart : MAXLONGLONG;
	client->user = copy_sid(user);
	if (client->user)
		return client;
	free_client(client);
	return NULL;
}
