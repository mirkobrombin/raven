/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The access checks of authz.dll: what the lists of an object's security descriptors give a client. The entries are read in their order, and
 * each right is settled by the first entry about it. A client with restricted identifiers gets what both it and they are given. */
#include "authz.h"

/* The numbers of the privileges that give rights no list does. */
enum { security_privilege = 8, take_ownership_privilege = 9 };

/* An object and the parts below it that the program names, each with what is settled about it. */
struct node {
	const OBJECT_TYPE_LIST *type;
	ACCESS_MASK granted, denied;
};

struct check {
	const struct client *client;
	const AUTHZ_ACCESS_REQUEST *request;
	struct node *nodes;
	DWORD count;
	PSID owner;
	BOOL restricted;
};

struct results {
	struct client *client;
	PSECURITY_DESCRIPTOR *descriptors;
	DWORD count;
	BOOL borrowed;
};

/* ---- whom an entry is about ---- */

static BOOL holds(const struct sids *list, PSID sid, BOOL deny)
{
	DWORD index;

	for (index = 0; index < list->count; ++index)
		if (EqualSid(list->items[index].Sid, sid) &&
			(list->items[index].Attributes & SE_GROUP_ENABLED || (deny && list->items[index].Attributes & SE_GROUP_USE_FOR_DENY_ONLY)))
			return TRUE;
	return FALSE;
}

static BOOL is_client(const struct check *check, PSID sid, BOOL deny)
{
	/* The entry for the object itself stands for the identifier the object has. */
	if (check->request->PrincipalSelfSid && IsWellKnownSid(sid, WinSelfSid))
		sid = check->request->PrincipalSelfSid;
	if (check->restricted) {
		DWORD index;

		for (index = 0; index < check->client->restricted.count; ++index)
			if (EqualSid(check->client->restricted.items[index].Sid, sid))
				return TRUE;
		return FALSE;
	}
	return EqualSid(check->client->user, sid) || holds(&check->client->groups, sid, deny);
}

static BOOL has_privilege(const struct client *client, DWORD number)
{
	DWORD index;

	for (index = 0; client->privileges && index < client->privileges->PrivilegeCount; ++index) {
		const LUID_AND_ATTRIBUTES *const privilege = &client->privileges->Privileges[index];

		if (privilege->Luid.LowPart == number && !privilege->Luid.HighPart)
			return (privilege->Attributes & SE_PRIVILEGE_ENABLED) != 0;
	}
	return FALSE;
}

/* ---- the object and its parts ---- */

static DWORD after_children(const struct check *check, DWORD index)
{
	DWORD next = index + 1;

	while (next < check->count && check->nodes[next].type->Level > check->nodes[index].type->Level)
		++next;
	return next;
}

static void settle(struct node *node, ACCESS_MASK rights, BOOL deny)
{
	if (deny)
		node->denied |= rights & ~node->granted;
	else
		node->granted |= rights & ~node->denied;
}
