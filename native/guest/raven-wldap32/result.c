/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wldap32 component: the answers of a directory, as they come in and as programs take them. */
#include "directory.h"

message *message_of(LDAPMessage *public) { return CONTAINING_RECORD(public, message, public); }

/* ---- coming in: under the lock ---- */

static BOOL is_entry(const message *one)
{
	return one->public.lm_msgtype == LDAP_RES_SEARCH_ENTRY || one->public.lm_msgtype == LDAP_RES_REFERRAL || one->public.lm_msgtype == 0x79;
}

static message *read_message(connection *self, const part *whole)
{
	message *const made = make_room(sizeof *made);
	part rest, found;
	LONG id;
	BYTE tag;
	if (!made || !(made->bytes = copy_bytes(whole->at, whole->end - whole->at))) {
		give_back(made);
		return NULL;
	}
	rest.at = made->bytes;
	rest.end = made->bytes + (whole->end - whole->at);
	if (!take_number(&rest, INTEGER_TAG, &id) || !next_part(&rest, &tag, &made->body)) {
		give_back(made->bytes);
		give_back(made);
		return NULL;
	}
	made->public.lm_msgid = id;
	made->public.lm_msgtype = tag;
	made->public.lm_ber = made->bytes;
	made->public.lm_time = GetTickCount();
	made->public.Connection = &self->public;
	if (take_part(&rest, 0xa0, &found))
		made->controls = found;
	if (!is_entry(made)) {
		part body = made->body;
		LONG code = LDAP_DECODING_ERROR;
		take_number(&body, ENUM_TAG, &code);
		made->public.lm_returncode = code;
	}
	return made;
}

static void add_message(request *to, message *one)
{
	if (to->last)
		to->last->public.lm_chain = &one->public;
	else
		to->first = one;
	to->last = one;
	if (!is_entry(one))
		to->done = TRUE;
}

/* Takes the messages that are whole out of what was read. */
static void hear(connection *self)
{
	DWORD used = 0;
	while (used < self->plain.size) {
		const part all = {self->plain.bytes + used, self->plain.bytes + self->plain.size};
		part rest = all, whole;
		request *asked;
		message *one;
		BYTE tag;
		if (*all.at != SEQUENCE_TAG) {
			self->lost = TRUE;
			break;
		}
		if (!next_part(&rest, &tag, &whole)) {
			/* The rest is on its way, but a datagram has no rest. */
			if (self->datagrams)
				used = self->plain.size;
			break;
		}
		used += (DWORD)(rest.at - all.at);
		if (!(one = read_message(self, &whole))) {
			self->lost = TRUE;
			break;
		}
		if ((asked = request_of(self, one->public.lm_msgid)))
			add_message(asked, one);
		else {
			/* A message without a request says that the server closes the connection. */
			if (!one->public.lm_msgid && one->public.lm_msgtype == LDAP_RES_EXTENDED)
				self->lost = TRUE;
			ldap_msgfree(&one->public);
		}
	}
	if (used)
		drop_bytes(&self->plain, used);
}

/* ---- going out ---- */

static request *with_messages(connection *self, ULONG id, ULONG all)
{
	request *one;
	for (one = self->requests; one; one = one->next)
		if ((id == ~0u || one->id == id) && (all == LDAP_MSG_ALL ? one->done : one->first != NULL))
			return one;
	return NULL;
}

/* One message, or all that are there; the request goes with its last one. */
static ULONG hand_out(connection *self, request *from, ULONG all, LDAPMessage **out)
{
	message *const first = from->first;
	ULONG type;
	if (all == LDAP_MSG_ONE) {
		from->first = first->public.lm_chain ? message_of(first->public.lm_chain) : NULL;
		first->public.lm_chain = NULL;
		if (!from->first)
			from->last = NULL;
		type = first->public.lm_msgtype;
	} else {
		type = from->last->public.lm_msgtype;
		from->first = from->last = NULL;
	}
	if (from->done && !from->first)
		remove_request(self, from);
	*out = &first->public;
	return type;
}

static BOOL any_to_follow(const connection *self, ULONG id, ULONG *found)
{
	const request *one;
	for (one = self->requests; one; one = one->next)
		if ((id == ~0u || one->id == id) && may_follow(self, one)) {
			*found = one->id;
			return TRUE;
		}
	return FALSE;
}

/* Datagrams get lost, so they are sent again until an answer comes. */
static void send_again(connection *self, ULONG id)
{
	const request *const one = request_of(self, id);
	if (one && one->sent)
		send_bytes(self, one->sent, one->sent_size);
}
