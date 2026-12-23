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

static BOOL take_token(struct client *client, HANDLE token, BOOL with_groups)
{
	DWORD size;
	TOKEN_GROUPS *groups;
	BOOL done = TRUE;

	client->privileges = token_information(token, TokenPrivileges, &client->privileges_size);
	GetTokenInformation(token, TokenStatistics, &client->statistics, sizeof client->statistics, &size);
	if (!with_groups)
		return TRUE;
	groups = token_information(token, TokenGroups, &size);
	if (!groups)
		return FALSE;
	done = add_sids(&client->groups, groups->Groups, groups->GroupCount);
	release(groups);
	groups = done ? token_information(token, TokenRestrictedSids, &size) : NULL;
	if (groups)
		done = add_sids(&client->restricted, groups->Groups, groups->GroupCount);
	release(groups);
	return done;
}

EXPORT BOOL WINAPI AuthzInitializeContextFromToken(DWORD flags, HANDLE token, AUTHZ_RESOURCE_MANAGER_HANDLE manager, PLARGE_INTEGER expiration,
	LUID identifier, PVOID argument, PAUTHZ_CLIENT_CONTEXT_HANDLE out)
{
	struct client *client;
	TOKEN_USER *user;
	DWORD size;

	if (!token || !manager || !out)
		return fail(ERROR_INVALID_PARAMETER);
	user = token_information(token, TokenUser, &size);
	if (!user)
		return FALSE;
	client = new_client((struct manager *)manager, user->User.Sid, expiration, identifier);
	release(user);
	if (!client)
		return FALSE;
	if (!take_token(client, token, !(flags & AUTHZ_SKIP_TOKEN_GROUPS))) {
		free_client(client);
		return FALSE;
	}
	return finish(client, argument, out);
}

/* The groups of an account that is not the one the program runs as: those everybody who signed in belongs to. */
static BOOL add_common_groups(struct client *client)
{
	static const WELL_KNOWN_SID_TYPE common[] = {WinWorldSid, WinAuthenticatedUserSid, WinBuiltinUsersSid};
	unsigned int index;

	for (index = 0; index < ARRAYSIZE(common); ++index) {
		BYTE sid[SECURITY_MAX_SID_SIZE];
		DWORD size = sizeof sid;
		const SID_AND_ATTRIBUTES group = {sid, SE_GROUP_MANDATORY | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_ENABLED};

		if (!CreateWellKnownSid(common[index], NULL, sid, &size) || !add_sids(&client->groups, &group, 1))
			return FALSE;
	}
	return TRUE;
}

EXPORT BOOL WINAPI AuthzInitializeContextFromSid(DWORD flags, PSID sid, AUTHZ_RESOURCE_MANAGER_HANDLE manager, PLARGE_INTEGER expiration,
	LUID identifier, PVOID argument, PAUTHZ_CLIENT_CONTEXT_HANDLE out)
{
	const BOOL with_groups = !(flags & AUTHZ_SKIP_TOKEN_GROUPS);
	struct client *client;
	TOKEN_USER *user;
	HANDLE token;
	DWORD size;
	BOOL done, own;

	if (!sid || !IsValidSid(sid) || !manager || !out)
		return fail(ERROR_INVALID_PARAMETER);
	client = new_client((struct manager *)manager, sid, expiration, identifier);
	if (!client)
		return FALSE;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
		free_client(client);
		return FALSE;
	}
	user = token_information(token, TokenUser, &size);
	own = user && EqualSid(user->User.Sid, sid);
	release(user);
	done = own ? take_token(client, token, with_groups) : !with_groups || add_common_groups(client);
	CloseHandle(token);
	if (!done) {
		free_client(client);
		return FALSE;
	}
	/* Privileges are only looked up for an account when the program asks for them. */
	if (!(flags & AUTHZ_COMPUTE_PRIVILEGES)) {
		release(client->privileges);
		client->privileges = NULL;
	}
	return finish(client, argument, out);
}

static struct client *copy_client(const struct client *from, const LARGE_INTEGER *expiration, LUID identifier)
{
	struct client *const client = new_client(from->manager, from->user, expiration, identifier);

	if (!client)
		return NULL;
	client->statistics = from->statistics;
	if (from->privileges) {
		client->privileges = allocate(from->privileges_size);
		if (!client->privileges) {
			free_client(client);
			return NULL;
		}
		CopyMemory(client->privileges, from->privileges, from->privileges_size);
		client->privileges_size = from->privileges_size;
	}
	if (add_sids(&client->groups, from->groups.items, from->groups.count) && add_sids(&client->restricted, from->restricted.items, from->restricted.count))
		return client;
	free_client(client);
	return NULL;
}

EXPORT BOOL WINAPI AuthzInitializeContextFromAuthzContext(DWORD flags, AUTHZ_CLIENT_CONTEXT_HANDLE from, PLARGE_INTEGER expiration, LUID identifier,
	PVOID argument, PAUTHZ_CLIENT_CONTEXT_HANDLE out)
{
	struct client *client;

	if (!from || !out)
		return fail(ERROR_INVALID_PARAMETER);
	client = copy_client((struct client *)from, expiration, identifier);
	return client && finish(client, argument, out);
}

EXPORT BOOL WINAPI AuthzAddSidsToContext(AUTHZ_CLIENT_CONTEXT_HANDLE from, PSID_AND_ATTRIBUTES sids, DWORD count, PSID_AND_ATTRIBUTES restricted,
	DWORD restricted_count, PAUTHZ_CLIENT_CONTEXT_HANDLE out)
{
	const struct client *const old = (struct client *)from;
	struct client *client;

	if (!from || !out || (count && !sids) || (restricted_count && !restricted))
		return fail(ERROR_INVALID_PARAMETER);
	client = copy_client(old, &old->expiration, old->identifier);
	if (!client)
		return FALSE;
	if (!add_sids(&client->groups, sids, count) || !add_sids(&client->restricted, restricted, restricted_count)) {
		free_client(client);
		return FALSE;
	}
	*out = (AUTHZ_CLIENT_CONTEXT_HANDLE)client;
	return TRUE;
}

EXPORT BOOL WINAPI AuthzFreeContext(AUTHZ_CLIENT_CONTEXT_HANDLE client)
{
	if (!client)
		return fail(ERROR_INVALID_PARAMETER);
	free_client((struct client *)client);
	return TRUE;
}

/* ---- what a context holds ---- */

/* Security identifiers behind the array that points to them, as a token hands them out. */
static BYTE *place_sid(SID_AND_ATTRIBUTES *item, PSID sid, DWORD attributes, BYTE *at)
{
	const DWORD size = GetLengthSid(sid);

	CopySid(size, at, sid);
	item->Sid = at;
	item->Attributes = attributes;
	return at + ((size + 3) & ~3u);
}

static DWORD list_size(const struct sids *list)
{
	DWORD size = FIELD_OFFSET(TOKEN_GROUPS, Groups[list->count]), index;

	for (index = 0; index < list->count; ++index)
		size += (GetLengthSid(list->items[index].Sid) + 3) & ~3u;
	return max(size, sizeof(TOKEN_GROUPS));
}

static void place_list(const struct sids *list, TOKEN_GROUPS *out)
{
	BYTE *at = (BYTE *)&out->Groups[list->count];
	DWORD index;

	out->GroupCount = list->count;
	for (index = 0; index < list->count; ++index)
		at = place_sid(&out->Groups[index], list->items[index].Sid, list->items[index].Attributes, at);
}

EXPORT BOOL WINAPI AuthzGetInformationFromContext(AUTHZ_CLIENT_CONTEXT_HANDLE handle, AUTHZ_CONTEXT_INFORMATION_CLASS kind, DWORD room, PDWORD needed,
	PVOID buffer)
{
	static const TOKEN_PRIVILEGES none;
	const struct client *const client = (struct client *)handle;
	const struct sids *list = NULL;
	const void *plain = NULL;
	DWORD size;

	if (!client || !needed)
		return fail(ERROR_INVALID_PARAMETER);
	switch (kind) {
	case AuthzContextInfoUserSid: size = sizeof(TOKEN_USER) + GetLengthSid(client->user); break;
	case AuthzContextInfoGroupsSids: list = &client->groups; break;
	case AuthzContextInfoRestrictedSids: list = &client->restricted; break;
	case AuthzContextInfoPrivileges:
		plain = client->privileges ? client->privileges : &none;
		size = client->privileges ? client->privileges_size : sizeof none;
		break;
	case AuthzContextInfoExpirationTime: plain = &client->expiration; size = sizeof client->expiration; break;
	case AuthzContextInfoIdentifier: plain = &client->identifier; size = sizeof client->identifier; break;
	case AuthzContextInfoAuthenticationId: plain = &client->statistics.AuthenticationId; size = sizeof(LUID); break;
	default: return fail(ERROR_INVALID_PARAMETER);
	}
	if (list)
		size = list_size(list);
	*needed = size;
	if (!buffer || room < size)
		return fail(ERROR_INSUFFICIENT_BUFFER);
	if (list)
		place_list(list, buffer);
	else if (plain)
		CopyMemory(buffer, plain, size);
	else
		place_sid(&((TOKEN_USER *)buffer)->User, client->user, 0, (BYTE *)buffer + sizeof(TOKEN_USER));
	return TRUE;
}

/* ---- claims ---- */

/* Contexts hold no claims, which only domains hand out and only conditional entries of access lists look at. */
EXPORT BOOL WINAPI AuthzModifySecurityAttributes(AUTHZ_CLIENT_CONTEXT_HANDLE client, PAUTHZ_SECURITY_ATTRIBUTE_OPERATION operations,
	PAUTHZ_SECURITY_ATTRIBUTES_INFORMATION attributes)
{
	return fail(ERROR_NOT_SUPPORTED);
}

EXPORT BOOL WINAPI AuthzModifyClaims(AUTHZ_CLIENT_CONTEXT_HANDLE client, AUTHZ_CONTEXT_INFORMATION_CLASS kind, PAUTHZ_SECURITY_ATTRIBUTE_OPERATION operations,
	PAUTHZ_SECURITY_ATTRIBUTES_INFORMATION claims)
{
	return fail(ERROR_NOT_SUPPORTED);
}

EXPORT BOOL WINAPI AuthzModifySids(AUTHZ_CLIENT_CONTEXT_HANDLE client, AUTHZ_CONTEXT_INFORMATION_CLASS kind, PAUTHZ_SID_OPERATION operations,
	PTOKEN_GROUPS sids)
{
	return fail(ERROR_NOT_SUPPORTED);
}

EXPORT BOOL WINAPI AuthzSetAppContainerInformation(AUTHZ_CLIENT_CONTEXT_HANDLE client, PSID container, DWORD count, PSID_AND_ATTRIBUTES capabilities)
{
	return fail(ERROR_NOT_SUPPORTED);
}

EXPORT BOOL WINAPI AuthzInitializeCompoundContext(AUTHZ_CLIENT_CONTEXT_HANDLE user, AUTHZ_CLIENT_CONTEXT_HANDLE device, PAUTHZ_CLIENT_CONTEXT_HANDLE out)
{
	return fail(ERROR_NOT_SUPPORTED);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	return TRUE;
}
