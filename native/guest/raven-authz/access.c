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

/* An entry about a part is about all below it. What is denied to a part is denied to the whole, and what all parts are given the whole is. */
static void apply(struct check *check, DWORD index, ACCESS_MASK rights, BOOL deny)
{
	const DWORD end = check->count > 1 ? after_children(check, index) : 1;
	DWORD at, above = index;

	for (at = index; at < end; ++at)
		settle(&check->nodes[at], rights, deny);
	while (above) {
		DWORD parent = above - 1, child;
		ACCESS_MASK shared = rights;

		while (parent && check->nodes[parent].type->Level >= check->nodes[above].type->Level)
			--parent;
		for (child = parent + 1; !deny && child < after_children(check, parent); child = after_children(check, child))
			shared &= check->nodes[child].granted;
		settle(&check->nodes[parent], shared, deny);
		above = parent;
	}
}

/* ---- entries ---- */

struct entry {
	BOOL deny, dynamic;
	ACCESS_MASK rights;
	const GUID *type;
	PSID sid;
};

static BOOL read_entry(const ACE_HEADER *header, struct entry *entry)
{
	const BYTE *at = (const BYTE *)(header + 1);
	BOOL object = FALSE;

	ZeroMemory(entry, sizeof *entry);
	switch (header->AceType) {
	case ACCESS_ALLOWED_ACE_TYPE: break;
	case ACCESS_DENIED_ACE_TYPE: entry->deny = TRUE; break;
	case ACCESS_ALLOWED_OBJECT_ACE_TYPE: object = TRUE; break;
	case ACCESS_DENIED_OBJECT_ACE_TYPE: object = entry->deny = TRUE; break;
	case ACCESS_ALLOWED_CALLBACK_ACE_TYPE: entry->dynamic = TRUE; break;
	case ACCESS_DENIED_CALLBACK_ACE_TYPE: entry->dynamic = entry->deny = TRUE; break;
	case ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE: entry->dynamic = object = TRUE; break;
	case ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE: entry->dynamic = object = entry->deny = TRUE; break;
	default: return FALSE;
	}
	entry->rights = *(const ACCESS_MASK *)at;
	at += sizeof(ACCESS_MASK);
	if (object) {
		const DWORD present = *(const DWORD *)at;

		at += sizeof(DWORD);
		if (present & ACE_OBJECT_TYPE_PRESENT) {
			entry->type = (const GUID *)at;
			at += sizeof(GUID);
		}
		if (present & ACE_INHERITED_OBJECT_TYPE_PRESENT)
			at += sizeof(GUID);
	}
	entry->sid = (PSID)at;
	return !(header->AceFlags & INHERIT_ONLY_ACE);
}

/* An entry with a condition counts when the program's function says so; without an answer it takes rights and gives none. */
static BOOL condition_met(const struct check *check, ACE_HEADER *header, const struct entry *entry, BOOL *failed)
{
	const PFN_AUTHZ_DYNAMIC_ACCESS_CHECK ask = check->client->manager->check;
	BOOL met = FALSE;

	if (!ask)
		return entry->deny;
	if (!ask((AUTHZ_CLIENT_CONTEXT_HANDLE)check->client, header, check->request->OptionalArguments, &met))
		*failed = TRUE;
	return met;
}

static BOOL same_guid(const GUID *one, const GUID *other)
{
	const DWORD *a = (const DWORD *)one, *b = (const DWORD *)other;

	return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
}

static BOOL walk(struct check *check, PACL list)
{
	DWORD index, at;
	BOOL failed = FALSE;

	for (index = 0; index < list->AceCount && !failed; ++index) {
		struct entry entry;
		void *header;

		if (!GetAce(list, index, &header))
			return FALSE;
		if (!read_entry(header, &entry) || !is_client(check, entry.sid, entry.deny) || (entry.dynamic && !condition_met(check, header, &entry, &failed)))
			continue;
		if (!entry.type) {
			apply(check, 0, entry.rights, entry.deny);
		} else if (check->nodes[0].type) {
			for (at = 0; at < check->count; ++at)
				if (check->nodes[at].type->ObjectType && same_guid(check->nodes[at].type->ObjectType, entry.type))
					break;
			if (at < check->count)
				apply(check, at, entry.rights, entry.deny);
		} else if (entry.deny) {
			/* A program that names no parts is refused what a part is refused, and given nothing for a part. */
			apply(check, 0, entry.rights, TRUE);
		}
	}
	return !failed;
}

/* ---- the check ---- */

/* Whether the lists say themselves what the owner may do, in place of what an owner always may. */
static BOOL owner_rights_listed(PSECURITY_DESCRIPTOR *descriptors, DWORD count)
{
	DWORD at, index;

	for (at = 0; at < count; ++at) {
		BOOL present = FALSE, defaulted;
		PACL list = NULL;

		if (!GetSecurityDescriptorDacl(descriptors[at], &present, &list, &defaulted) || !present || !list)
			continue;
		for (index = 0; index < list->AceCount; ++index) {
			struct entry entry;
			void *header;

			if (GetAce(list, index, &header) && read_entry(header, &entry) && IsWellKnownSid(entry.sid, WinCreatorOwnerRightsSid))
				return TRUE;
		}
	}
	return FALSE;
}

static BOOL settle_all(struct check *check, PSECURITY_DESCRIPTOR *descriptors, DWORD count)
{
	const BOOL listed = owner_rights_listed(descriptors, count);
	DWORD at;

	if (check->owner && !listed && is_client(check, check->owner, FALSE))
		apply(check, 0, READ_CONTROL | WRITE_DAC, FALSE);
	for (at = 0; at < count; ++at) {
		BOOL present = FALSE, defaulted;
		PACL list = NULL;

		if (!GetSecurityDescriptorDacl(descriptors[at], &present, &list, &defaulted))
			return FALSE;
		/* An object without a list is open to all. */
		if (!present || !list)
			apply(check, 0, STANDARD_RIGHTS_ALL | SPECIFIC_RIGHTS_ALL, FALSE);
		else if (!walk(check, list))
			return FALSE;
	}
	return TRUE;
}

static BOOL evaluate(const struct client *client, const AUTHZ_ACCESS_REQUEST *request, PSECURITY_DESCRIPTOR *descriptors, DWORD count, AUTHZ_ACCESS_REPLY *reply)
{
	const DWORD parts = max(request->ObjectTypeListLength, 1);
	const ACCESS_MASK wanted = request->DesiredAccess & ~(MAXIMUM_ALLOWED | ACCESS_SYSTEM_SECURITY);
	struct node *const nodes = allocate(2 * parts * sizeof *nodes);
	struct check check = {client, request, nodes, parts, NULL, FALSE};
	BOOL defaulted, done = TRUE;
	DWORD index, turn;

	if (!nodes)
		return FALSE;
	for (index = 0; index < 2 * parts; ++index)
		nodes[index].type = request->ObjectTypeListLength ? &request->ObjectTypeList[index % parts] : NULL;
	GetSecurityDescriptorOwner(descriptors[0], &check.owner, &defaulted);
	for (turn = 0; turn < (client->restricted.count ? 2 : 1) && done; ++turn) {
		check.nodes = nodes + turn * parts;
		check.restricted = turn != 0;
		done = settle_all(&check, descriptors, count);
	}
	for (index = 0; done && index < reply->ResultListLength; ++index) {
		ACCESS_MASK given = nodes[index].granted;
		DWORD error = ERROR_SUCCESS;

		if (client->restricted.count)
			given &= nodes[parts + index].granted;
		if (has_privilege(client, take_ownership_privilege))
			given |= WRITE_OWNER;
		if (request->DesiredAccess & ACCESS_SYSTEM_SECURITY && !has_privilege(client, security_privilege))
			error = ERROR_PRIVILEGE_NOT_HELD;
		else if (wanted & ~given || !request->DesiredAccess || (request->DesiredAccess == MAXIMUM_ALLOWED && !given))
			error = ERROR_ACCESS_DENIED;
		reply->Error[index] = error;
		reply->GrantedAccessMask[index] = error ? 0 : (request->DesiredAccess & MAXIMUM_ALLOWED ? given : wanted) |
			(request->DesiredAccess & ACCESS_SYSTEM_SECURITY);
		if (reply->SaclEvaluationResults)
			reply->SaclEvaluationResults[index] = 0;
	}
	release(nodes);
	return done;
}

/* A program asks about the whole object or about each part it names, which come as a tree in the order of a walk through it. */
static BOOL sound(const AUTHZ_ACCESS_REQUEST *request, const AUTHZ_ACCESS_REPLY *reply)
{
	DWORD index;

	if (!request || !reply || !reply->GrantedAccessMask || !reply->Error || !reply->ResultListLength)
		return FALSE;
	if (reply->ResultListLength != 1 && reply->ResultListLength != request->ObjectTypeListLength)
		return FALSE;
	if (request->ObjectTypeListLength && (!request->ObjectTypeList || request->ObjectTypeList[0].Level))
		return FALSE;
	for (index = 1; index < request->ObjectTypeListLength; ++index)
		if (!request->ObjectTypeList[index].Level || request->ObjectTypeList[index].Level > request->ObjectTypeList[index - 1].Level + 1)
			return FALSE;
	return TRUE;
}

/* ---- kept results ---- */

static void free_results(struct results *results)
{
	DWORD index;

	for (index = 0; !results->borrowed && index < results->count; ++index)
		release(results->descriptors[index]);
	release(results->descriptors);
	release(results);
}

static PSECURITY_DESCRIPTOR copy_descriptor(PSECURITY_DESCRIPTOR from)
{
	SECURITY_DESCRIPTOR_CONTROL control;
	PSECURITY_DESCRIPTOR copy;
	DWORD size, revision;

	if (!GetSecurityDescriptorControl(from, &control, &revision))
		return NULL;
	size = GetSecurityDescriptorLength(from);
	copy = allocate(size);
	if (!copy)
		return NULL;
	if (control & SE_SELF_RELATIVE) {
		CopyMemory(copy, from, size);
	} else if (!MakeSelfRelativeSD(from, copy, &size)) {
		release(copy);
		return NULL;
	}
	return copy;
}

static struct results *keep(struct client *client, PSECURITY_DESCRIPTOR *descriptors, DWORD count, BOOL borrowed)
{
	struct results *const results = allocate(sizeof *results);

	if (!results)
		return NULL;
	results->client = client;
	results->borrowed = borrowed;
	results->descriptors = allocate(count * sizeof *descriptors);
	while (results->descriptors && results->count < count) {
		results->descriptors[results->count] = borrowed ? descriptors[results->count] : copy_descriptor(descriptors[results->count]);
		if (!results->descriptors[results->count])
			break;
		++results->count;
	}
	if (results->count == count)
		return results;
	free_results(results);
	return NULL;
}

EXPORT BOOL WINAPI AuthzAccessCheck(DWORD flags, AUTHZ_CLIENT_CONTEXT_HANDLE client, PAUTHZ_ACCESS_REQUEST request, AUTHZ_AUDIT_EVENT_HANDLE audit,
	PSECURITY_DESCRIPTOR descriptor, PSECURITY_DESCRIPTOR *more, DWORD more_count, PAUTHZ_ACCESS_REPLY reply, PAUTHZ_ACCESS_CHECK_RESULTS_HANDLE results)
{
	PSECURITY_DESCRIPTOR *all;
	DWORD index;
	BOOL done;

	if (!client || !descriptor || (more_count && !more) || !sound(request, reply))
		return fail(ERROR_INVALID_PARAMETER);
	all = allocate((more_count + 1) * sizeof *all);
	if (!all)
		return FALSE;
	all[0] = descriptor;
	for (index = 0; index < more_count; ++index)
		all[index + 1] = more[index];
	done = evaluate((struct client *)client, request, all, more_count + 1, reply);
	if (done && results) {
		*results = (AUTHZ_ACCESS_CHECK_RESULTS_HANDLE)keep((struct client *)client, all, more_count + 1, (flags & AUTHZ_ACCESS_CHECK_NO_DEEP_COPY_SD) != 0);
		done = *results != NULL;
	}
	release(all);
	return done;
}

EXPORT BOOL WINAPI AuthzCachedAccessCheck(DWORD flags, AUTHZ_ACCESS_CHECK_RESULTS_HANDLE handle, PAUTHZ_ACCESS_REQUEST request, AUTHZ_AUDIT_EVENT_HANDLE audit,
	PAUTHZ_ACCESS_REPLY reply)
{
	const struct results *const results = (struct results *)handle;

	if (!results || !sound(request, reply))
		return fail(ERROR_INVALID_PARAMETER);
	return evaluate(results->client, request, results->descriptors, results->count, reply);
}

EXPORT BOOL WINAPI AuthzFreeHandle(AUTHZ_ACCESS_CHECK_RESULTS_HANDLE results)
{
	if (!results)
		return fail(ERROR_INVALID_PARAMETER);
	free_results((struct results *)results);
	return TRUE;
}
