/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wldap32 component: the requests under way, and what programs ask a directory for. */
#include "directory.h"

/* ---- under way ---- */

request *request_of(connection *self, ULONG id)
{
	request *one;
	for (one = self->requests; one && one->id != id; one = one->next)
		;
	return one;
}

void remove_request(connection *self, request *gone)
{
	request **link = &self->requests;
	while (*link && *link != gone)
		link = &(*link)->next;
	if (*link)
		*link = gone->next;
	if (gone->first)
		ldap_msgfree(&gone->first->public);
	give_back(gone->target);
	give_back(gone->rest);
	give_back(gone->sent);
	give_back(gone);
}

ULONG begin_request(connection *self, draft *out, BYTE tag)
{
	ULONG status = LDAP_SUCCESS;
	memset(out, 0, sizeof *out);
	if (self->connected && self->lost) {
		const BOOL again = self->bound;
		close_wire(self);
		EnterCriticalSection(&self->lock);
		while (self->requests)
			remove_request(self, self->requests);
		LeaveCriticalSection(&self->lock);
		if (!(status = open_wire(self, INFINITE)) && again && tag != LDAP_BIND_CMD)
			status = bind_as(self, self->user, self->password, self->method, self->identity);
	} else if (!self->connected) {
		status = open_wire(self, INFINITE);
	}
	if (status)
		return status;
	EnterCriticalSection(&self->lock);
	out->id = self->next_id++;
	if (self->next_id > 0x7fffffff)
		self->next_id = 1;
	LeaveCriticalSection(&self->lock);
	out->tag = tag;
	out->whole = begin(&out->to, SEQUENCE_TAG);
	put_number(&out->to, INTEGER_TAG, out->id);
	/* Only the structured operations have bit 5. */
	if (tag & 0x20)
		out->operation = begin(&out->to, tag);
	return LDAP_SUCCESS;
}

void put_target(draft *to, char *target, ULONG scope)
{
	to->target = target;
	to->scope = scope;
	put_text(&to->to, to->tag & 0x20 ? OCTETS_TAG : to->tag, target);
	if (to->tag == LDAP_SEARCH_CMD)
		put_number(&to->to, ENUM_TAG, scope);
	to->rest = to->to.size;
}

static ULONG remember(connection *self, draft *what)
{
	request *const made = make_room(sizeof *made);
	if (!made)
		return LDAP_NO_MEMORY;
	made->id = what->id;
	made->tag = what->tag;
	made->scope = what->scope;
	if (what->target) {
		made->rest_size = what->to.size - what->rest;
		made->rest = copy_bytes(what->to.bytes + what->rest, made->rest_size);
		made->target = what->target;
		what->target = NULL;
	}
	EnterCriticalSection(&self->lock);
	made->next = self->requests;
	self->requests = made;
	LeaveCriticalSection(&self->lock);
	return LDAP_SUCCESS;
}
