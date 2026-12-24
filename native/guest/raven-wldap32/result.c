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

ULONG take_result(connection *self, ULONG id, ULONG all, const struct l_timeval *timeout, LDAPMessage **out)
{
	const DWORD wait = timeout ? (DWORD)timeout->tv_sec * 1000 + (DWORD)timeout->tv_usec / 1000 : INFINITE;
	const DWORD began = GetTickCount();
	const DWORD step = self->datagrams ? max(self->public.ld_cldaptimeout, 1) * 1000 : INFINITE;
	ULONG type = ~0u, status, tries = 0, named;
	*out = NULL;
	EnterCriticalSection(&self->lock);
	for (;;) {
		const DWORD past = GetTickCount() - began;
		DWORD left = wait == INFINITE ? INFINITE : past < wait ? wait - past : 0;
		request *found;
		if (any_to_follow(self, id, &named)) {
			LeaveCriticalSection(&self->lock);
			follow_references(self, named);
			EnterCriticalSection(&self->lock);
			continue;
		}
		if ((found = with_messages(self, id, all))) {
			type = hand_out(self, found, all, out);
			status = LDAP_SUCCESS;
			break;
		}
		if (id == ~0u ? !self->requests : !request_of(self, id)) {
			status = LDAP_PARAM_ERROR;
			break;
		}
		if (self->lost) {
			status = LDAP_SERVER_DOWN;
			break;
		}
		if (self->reading) {
			if (!left || (!SleepConditionVariableCS(&self->heard, &self->lock, left) && GetLastError() == ERROR_TIMEOUT && left != INFINITE)) {
				status = LDAP_TIMEOUT;
				break;
			}
			continue;
		}
		self->reading = TRUE;
		LeaveCriticalSection(&self->lock);
		status = read_bytes(self, min(left, step));
		EnterCriticalSection(&self->lock);
		self->reading = FALSE;
		if (!status)
			hear(self);
		else if (status != LDAP_TIMEOUT)
			self->lost = TRUE;
		WakeAllConditionVariable(&self->heard);
		if (status == LDAP_TIMEOUT) {
			if (left > step && ++tries < self->public.ld_cldaptries && id != ~0u) {
				send_again(self, id);
				continue;
			}
			break;
		}
	}
	LeaveCriticalSection(&self->lock);
	report(self, status);
	return status == LDAP_TIMEOUT ? 0 : type;
}

ULONG __cdecl ldap_result(LDAP *ld, ULONG id, ULONG all, struct l_timeval *timeout, LDAPMessage **out)
{
	return ld && out ? take_result(connection_of(ld), id, all, timeout, out) : (set_last_error(LDAP_PARAM_ERROR), ~0u);
}

ULONG __cdecl ldap_msgfree(LDAPMessage *public)
{
	const ULONG type = public ? public->lm_msgtype : 0;
	while (public) {
		message *const one = message_of(public);
		public = public->lm_chain;
		give_back(one->bytes);
		give_back(one);
	}
	return type;
}

/* ---- what an answer says ---- */

ULONG read_result(connection *self, const message *from, part *rest)
{
	part body = from->body, matched, said;
	LONG code;
	if (!take_number(&body, ENUM_TAG, &code) || !take_part(&body, OCTETS_TAG, &matched) || !take_part(&body, OCTETS_TAG, &said))
		return LDAP_DECODING_ERROR;
	if (rest)
		*rest = body;
	give_back(self->matched);
	give_back(self->said);
	self->public.ld_matched = self->matched = matched.at < matched.end ? text_of(&matched) : NULL;
	self->public.ld_error = self->said = said.at < said.end ? text_of(&said) : NULL;
	return code;
}

/* The one of a chain that ends the answer. */
static message *result_in(LDAPMessage *chain)
{
	for (; chain; chain = chain->lm_chain)
		if (!is_entry(message_of(chain)))
			return message_of(chain);
	return NULL;
}

ULONG __cdecl ldap_result2error(LDAP *ld, LDAPMessage *answer, ULONG free_it)
{
	const message *const result = result_in(answer);
	ULONG status;
	if (!ld || !answer)
		return LDAP_PARAM_ERROR;
	status = result ? read_result(connection_of(ld), result, NULL) : LDAP_SUCCESS;
	if (free_it)
		ldap_msgfree(answer);
	return report(connection_of(ld), status);
}

ULONG finish_request(connection *self, ULONG status, const ULONG *id, LDAPMessage **out)
{
	const struct l_timeval limit = {(LONG)self->public.ld_timelimit, 0};
	LDAPMessage *answer = NULL;
	ULONG type;
	if (status)
		return report(self, status);
	type = take_result(self, *id, LDAP_MSG_ALL, limit.tv_sec ? &limit : NULL, &answer);
	if (!type) {
		ldap_abandon(&self->public, *id);
		return report(self, LDAP_TIMEOUT);
	}
	if (type == ~0u)
		return self->public.ld_errno;
	status = ldap_result2error(&self->public, answer, !out);
	if (out)
		*out = answer;
	return status;
}

ULONG number_or_error(connection *self, ULONG status, const ULONG *id)
{
	report(self, status);
	return status ? ~0u : *id;
}

/* The texts of a list of elements. */
static void **read_texts(part from, BOOL narrow)
{
	part count = from, found;
	DWORD size = 0;
	BYTE tag;
	void **made;
	while (next_part(&count, &tag, &found))
		++size;
	if (!size || !(made = make_room((size + 1) * sizeof *made)))
		return NULL;
	for (size = 0; next_part(&from, &tag, &found); ++size)
		if (!(made[size] = shown_text(&found, narrow)))
			break;
	return made;
}

static ULONG parse_result(LDAP *ld, LDAPMessage *answer, ULONG *code, void **matched, void **said, void ***references, void ***controls, BOOLEAN free_it,
	BOOL narrow)
{
	connection *const self = connection_of(ld);
	const message *const result = result_in(answer);
	ULONG status = LDAP_SUCCESS, found;
	part rest, list;
	if (matched)
		*matched = NULL;
	if (said)
		*said = NULL;
	if (references)
		*references = NULL;
	if (controls)
		*controls = NULL;
	if (!self || !answer)
		return LDAP_PARAM_ERROR;
	if (!result) {
		status = LDAP_NO_RESULTS_RETURNED;
	} else {
		if ((found = read_result(self, result, &rest)) == LDAP_DECODING_ERROR)
			status = found;
		if (code)
			*code = found;
		if (!status && matched)
			*matched = from_utf8(self->matched, -1, narrow);
		if (!status && said)
			*said = from_utf8(self->said, -1, narrow);
		if (!status && references && take_part(&rest, 0xa3, &list))
			*references = read_texts(list, narrow);
		if (controls)
			*controls = read_controls(&result->controls, narrow);
	}
	if (free_it)
		ldap_msgfree(answer);
	return report(self, status);
}

ULONG __cdecl ldap_parse_resultW(LDAP *ld, LDAPMessage *answer, ULONG *code, PWCHAR *matched, PWCHAR *said, PWCHAR **references, PLDAPControlW **controls,
	BOOLEAN free_it)
{
	return parse_result(ld, answer, code, (void **)matched, (void **)said, (void ***)references, (void ***)controls, free_it, FALSE);
}

ULONG __cdecl ldap_parse_resultA(LDAP *ld, LDAPMessage *answer, ULONG *code, PCHAR *matched, PCHAR *said, PCHAR **references, PLDAPControlA **controls,
	BOOLEAN free_it)
{
	return parse_result(ld, answer, code, (void **)matched, (void **)said, (void ***)references, (void ***)controls, free_it, TRUE);
}

static ULONG parse_extended(LDAP *ld, LDAPMessage *answer, void **identity, struct berval **data, BOOLEAN free_it, BOOL narrow)
{
	const message *const result = result_in(answer);
	ULONG status = LDAP_SUCCESS;
	part rest, found;
	BYTE tag;
	if (identity)
		*identity = NULL;
	if (data)
		*data = NULL;
	if (!ld || !answer)
		return LDAP_PARAM_ERROR;
	if (!result || result->public.lm_msgtype != LDAP_RES_EXTENDED || read_result(connection_of(ld), result, &rest) == LDAP_DECODING_ERROR)
		status = LDAP_DECODING_ERROR;
	while (!status && next_part(&rest, &tag, &found))
		if (tag == 0x8a && identity)
			*identity = shown_text(&found, narrow);
		else if (tag == 0x8b && data)
			*data = value_of(&found);
	if (free_it)
		ldap_msgfree(answer);
	return report(connection_of(ld), status);
}

ULONG __cdecl ldap_parse_extended_resultW(LDAP *ld, LDAPMessage *answer, PWCHAR *identity, struct berval **data, BOOLEAN free_it)
{
	return parse_extended(ld, answer, (void **)identity, data, free_it, FALSE);
}

ULONG __cdecl ldap_parse_extended_resultA(LDAP *ld, LDAPMessage *answer, PCHAR *identity, struct berval **data, BOOLEAN free_it)
{
	return parse_extended(ld, answer, (void **)identity, data, free_it, TRUE);
}

ULONG __cdecl ldap_parse_referenceW(LDAP *ld, LDAPMessage *answer, PWCHAR **out)
{
	if (!ld || !answer || !out || answer->lm_msgtype != LDAP_RES_REFERRAL)
		return LDAP_PARAM_ERROR;
	*out = (PWCHAR *)read_texts(message_of(answer)->body, FALSE);
	return report(connection_of(ld), *out ? LDAP_SUCCESS : LDAP_NO_MEMORY);
}

ULONG __cdecl ldap_parse_referenceA(LDAP *ld, LDAPMessage *answer, PCHAR **out)
{
	if (!ld || !answer || !out || answer->lm_msgtype != LDAP_RES_REFERRAL)
		return LDAP_PARAM_ERROR;
	*out = (PCHAR *)read_texts(message_of(answer)->body, TRUE);
	return report(connection_of(ld), *out ? LDAP_SUCCESS : LDAP_NO_MEMORY);
}

LDAP *__cdecl ldap_conn_from_msg(LDAP *first, LDAPMessage *answer)
{
	(void)first;
	return answer ? answer->Connection : NULL;
}
