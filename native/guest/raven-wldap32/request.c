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

ULONG send_request(connection *self, draft *what, void *const *controls, BOOL narrow, ULONG *id)
{
	ULONG status = LDAP_SUCCESS;
	request *sent;
	if (id)
		status = what->to.failed ? LDAP_NO_MEMORY : remember(self, what);
	if (what->tag & 0x20)
		end(&what->to, what->operation);
	put_controls(&what->to, controls, narrow);
	end(&what->to, what->whole);
	if (!status && what->to.failed)
		status = LDAP_NO_MEMORY;
	if (!status) {
		EnterCriticalSection(&self->sending);
		status = send_bytes(self, what->to.bytes, what->to.size);
		LeaveCriticalSection(&self->sending);
	}
	EnterCriticalSection(&self->lock);
	if ((sent = id ? request_of(self, what->id) : NULL)) {
		if (status) {
			remove_request(self, sent);
		} else if (self->datagrams) {
			sent->sent = what->to.bytes;
			sent->sent_size = what->to.size;
			what->to.bytes = NULL;
		}
	}
	LeaveCriticalSection(&self->lock);
	if (id)
		*id = status ? 0 : what->id;
	give_back(what->target);
	drop_writer(&what->to);
	return status;
}

/* ---- the forms of each call: with an ID as the answer, waiting, and the same two with controls ---- */

static LDAP *ready(LDAP *ld)
{
	/* No answer that is still to be read is about this error. */
	if (!ld)
		set_last_error(LDAP_PARAM_ERROR);
	return ld;
}

#define PARAMS(...) __VA_ARGS__
#define FORMS(name, letter, narrow, control, fields, ...) \
	ULONG __cdecl ldap_##name##letter(LDAP *ld, fields) \
	{ \
		ULONG id = 0; \
		return ready(ld) ? number_or_error(connection_of(ld), ask_##name(connection_of(ld), __VA_ARGS__, NULL, narrow, &id), &id) : ~0u; \
	} \
	ULONG __cdecl ldap_##name##_s##letter(LDAP *ld, fields) \
	{ \
		ULONG id = 0; \
		return ready(ld) ? finish_request(connection_of(ld), ask_##name(connection_of(ld), __VA_ARGS__, NULL, narrow, &id), &id, NULL) : LDAP_PARAM_ERROR; \
	} \
	ULONG __cdecl ldap_##name##_ext##letter(LDAP *ld, fields, control **controls, control **own, ULONG *id) \
	{ \
		(void)own; \
		return ready(ld) && id ? report(connection_of(ld), ask_##name(connection_of(ld), __VA_ARGS__, (void **)controls, narrow, id)) : LDAP_PARAM_ERROR; \
	} \
	ULONG __cdecl ldap_##name##_ext_s##letter(LDAP *ld, fields, control **controls, control **own) \
	{ \
		ULONG id = 0; \
		(void)own; \
		return ready(ld) ? finish_request(connection_of(ld), ask_##name(connection_of(ld), __VA_ARGS__, (void **)controls, narrow, &id), &id, NULL) : \
			LDAP_PARAM_ERROR; \
	}

/* ---- changes ---- */

static ULONG ask_delete(connection *self, const void *name, void *const *controls, BOOL narrow, ULONG *id)
{
	draft what;
	const ULONG status = begin_request(self, &what, (BYTE)LDAP_DELETE_CMD);
	if (status)
		return status;
	put_target(&what, to_utf8(name, narrow), 0);
	return send_request(self, &what, controls, narrow, id);
}

/* An attribute with its values; the structures of both widths are the same but for their texts. */
static void put_attribute(writer *to, const LDAPModA *what, BOOL narrow)
{
	const DWORD whole = begin(to, SEQUENCE_TAG);
	char *const name = to_utf8(what->mod_type, narrow);
	DWORD set, index;
	put_text(to, OCTETS_TAG, name);
	give_back(name);
	set = begin(to, SET_TAG);
	for (index = 0; what->mod_vals.modv_strvals && what->mod_vals.modv_strvals[index]; ++index)
		if (what->mod_op & LDAP_MOD_BVALUES) {
			const struct berval *const value = what->mod_vals.modv_bvals[index];
			put_bytes(to, OCTETS_TAG, value->bv_val, value->bv_len);
		} else {
			char *const value = to_utf8(what->mod_vals.modv_strvals[index], narrow);
			put_text(to, OCTETS_TAG, value);
			give_back(value);
		}
	end(to, set);
	end(to, whole);
}

static ULONG ask_with_attributes(connection *self, BYTE tag, const void *name, void *const *attributes, void *const *controls, BOOL narrow, ULONG *id)
{
	const LDAPModA *const *one = (const LDAPModA *const *)attributes;
	draft what;
	DWORD list;
	ULONG status;
	if (!one)
		return LDAP_PARAM_ERROR;
	if ((status = begin_request(self, &what, tag)))
		return status;
	put_target(&what, to_utf8(name, narrow), 0);
	list = begin(&what.to, SEQUENCE_TAG);
	for (; *one; ++one)
		if (tag == LDAP_MODIFY_CMD) {
			const DWORD change = begin(&what.to, SEQUENCE_TAG);
			put_number(&what.to, ENUM_TAG, (*one)->mod_op & ~LDAP_MOD_BVALUES);
			put_attribute(&what.to, *one, narrow);
			end(&what.to, change);
		} else {
			put_attribute(&what.to, *one, narrow);
		}
	end(&what.to, list);
	return send_request(self, &what, controls, narrow, id);
}

static ULONG ask_add(connection *self, const void *name, void *attributes, void *const *controls, BOOL narrow, ULONG *id)
{
	return ask_with_attributes(self, (BYTE)LDAP_ADD_CMD, name, attributes, controls, narrow, id);
}

static ULONG ask_modify(connection *self, const void *name, void *attributes, void *const *controls, BOOL narrow, ULONG *id)
{
	return ask_with_attributes(self, (BYTE)LDAP_MODIFY_CMD, name, attributes, controls, narrow, id);
}

FORMS(delete, W, FALSE, LDAPControlW, PARAMS(PWCHAR name), name)
FORMS(delete, A, TRUE, LDAPControlA, PARAMS(PCHAR name), name)
FORMS(add, W, FALSE, LDAPControlW, PARAMS(PWCHAR name, LDAPModW *attributes[]), name, attributes)
FORMS(add, A, TRUE, LDAPControlA, PARAMS(PCHAR name, LDAPModA *attributes[]), name, attributes)
FORMS(modify, W, FALSE, LDAPControlW, PARAMS(PWCHAR name, LDAPModW *changes[]), name, changes)
FORMS(modify, A, TRUE, LDAPControlA, PARAMS(PCHAR name, LDAPModA *changes[]), name, changes)

static ULONG ask_rename(connection *self, const void *name, const void *next, const void *parent, INT drop, void *const *controls, BOOL narrow, ULONG *id)
{
	draft what;
	char *text;
	const ULONG status = begin_request(self, &what, (BYTE)LDAP_MODRDN_CMD);
	if (status)
		return status;
	put_target(&what, to_utf8(name, narrow), 0);
	text = to_utf8(next, narrow);
	put_text(&what.to, OCTETS_TAG, text);
	give_back(text);
	put_flag(&what.to, BOOLEAN_TAG, drop);
	if (parent) {
		text = to_utf8(parent, narrow);
		put_text(&what.to, 0x80, text);
		give_back(text);
	}
	return send_request(self, &what, controls, narrow, id);
}

#define RENAMES(letter, narrow, text, control) \
	ULONG __cdecl ldap_modrdn2##letter(LDAP *ld, const text name, const text next, INT drop) \
	{ \
		ULONG id = 0; \
		return ready(ld) ? number_or_error(connection_of(ld), ask_rename(connection_of(ld), name, next, NULL, drop, NULL, narrow, &id), &id) : ~0u; \
	} \
	ULONG __cdecl ldap_modrdn2_s##letter(LDAP *ld, const text name, const text next, INT drop) \
	{ \
		ULONG id = 0; \
		return ready(ld) ? finish_request(connection_of(ld), ask_rename(connection_of(ld), name, next, NULL, drop, NULL, narrow, &id), &id, NULL) : \
			LDAP_PARAM_ERROR; \
	} \
	ULONG __cdecl ldap_modrdn##letter(LDAP *ld, const text name, const text next) { return ldap_modrdn2##letter(ld, name, next, TRUE); } \
	ULONG __cdecl ldap_modrdn_s##letter(LDAP *ld, const text name, const text next) { return ldap_modrdn2_s##letter(ld, name, next, TRUE); } \
	ULONG __cdecl ldap_rename_ext##letter(LDAP *ld, const text name, const text next, const text parent, INT drop, control **controls, control **own, ULONG *id) \
	{ \
		(void)own; \
		return ready(ld) && id ? report(connection_of(ld), ask_rename(connection_of(ld), name, next, parent, drop, (void **)controls, narrow, id)) : \
			LDAP_PARAM_ERROR; \
	} \
	ULONG __cdecl ldap_rename_ext_s##letter(LDAP *ld, const text name, const text next, const text parent, INT drop, control **controls, control **own) \
	{ \
		ULONG id = 0; \
		(void)own; \
		return ready(ld) ? finish_request(connection_of(ld), ask_rename(connection_of(ld), name, next, parent, drop, (void **)controls, narrow, &id), &id, NULL) : \
			LDAP_PARAM_ERROR; \
	}

RENAMES(W, FALSE, PWCHAR, LDAPControlW)
RENAMES(A, TRUE, PCHAR, LDAPControlA)

/* ---- comparing ---- */

static ULONG ask_compare(connection *self, const void *name, const void *attribute, const void *value, const struct berval *data, void *const *controls,
	BOOL narrow, ULONG *id)
{
	draft what;
	char *text;
	DWORD pair;
	const ULONG status = begin_request(self, &what, (BYTE)LDAP_COMPARE_CMD);
	if (status)
		return status;
	put_target(&what, to_utf8(name, narrow), 0);
	pair = begin(&what.to, SEQUENCE_TAG);
	text = to_utf8(attribute, narrow);
	put_text(&what.to, OCTETS_TAG, text);
	give_back(text);
	if (data) {
		put_bytes(&what.to, OCTETS_TAG, data->bv_val, data->bv_len);
	} else {
		text = to_utf8(value, narrow);
		put_text(&what.to, OCTETS_TAG, text);
		give_back(text);
	}
	end(&what.to, pair);
	return send_request(self, &what, controls, narrow, id);
}

#define COMPARES(letter, narrow, text, control) \
	ULONG __cdecl ldap_compare##letter(LDAP *ld, const text name, const text attribute, text value) \
	{ \
		ULONG id = 0; \
		return ready(ld) ? number_or_error(connection_of(ld), ask_compare(connection_of(ld), name, attribute, value, NULL, NULL, narrow, &id), &id) : ~0u; \
	} \
	ULONG __cdecl ldap_compare_s##letter(LDAP *ld, const text name, const text attribute, text value) \
	{ \
		ULONG id = 0; \
		return ready(ld) ? finish_request(connection_of(ld), ask_compare(connection_of(ld), name, attribute, value, NULL, NULL, narrow, &id), &id, NULL) : \
			LDAP_PARAM_ERROR; \
	} \
	ULONG __cdecl ldap_compare_ext##letter(LDAP *ld, const text name, const text attribute, const text value, struct berval *data, control **controls, \
		control **own, ULONG *id) \
	{ \
		(void)own; \
		return ready(ld) && id ? report(connection_of(ld), ask_compare(connection_of(ld), name, attribute, value, data, (void **)controls, narrow, id)) : \
			LDAP_PARAM_ERROR; \
	} \
	ULONG __cdecl ldap_compare_ext_s##letter(LDAP *ld, const text name, const text attribute, const text value, struct berval *data, control **controls, \
		control **own) \
	{ \
		ULONG id = 0; \
		(void)own; \
		return ready(ld) ? finish_request(connection_of(ld), ask_compare(connection_of(ld), name, attribute, value, data, (void **)controls, narrow, &id), &id, \
			NULL) : LDAP_PARAM_ERROR; \
	}

COMPARES(W, FALSE, PWCHAR, LDAPControlW)
COMPARES(A, TRUE, PCHAR, LDAPControlA)

/* ---- what this library does not know by itself ---- */

static ULONG ask_extended(connection *self, const void *identity, const struct berval *data, void *const *controls, BOOL narrow, ULONG *id)
{
	draft what;
	char *text;
	const ULONG status = begin_request(self, &what, (BYTE)LDAP_EXTENDED_CMD);
	if (status)
		return status;
	text = to_utf8(identity, narrow);
	put_text(&what.to, 0x80, text);
	give_back(text);
	if (data)
		put_bytes(&what.to, 0x81, data->bv_val, data->bv_len);
	return send_request(self, &what, controls, narrow, id);
}

#define EXTENDED(letter, narrow, text, control) \
	ULONG __cdecl ldap_extended_operation##letter(LDAP *ld, const text identity, struct berval *data, control **controls, control **own, ULONG *id) \
	{ \
		(void)own; \
		return ready(ld) && id && identity ? report(connection_of(ld), ask_extended(connection_of(ld), identity, data, (void **)controls, narrow, id)) : \
			LDAP_PARAM_ERROR; \
	} \
	ULONG __cdecl ldap_extended_operation_s##letter(LDAP *ld, text identity, struct berval *data, control **controls, control **own, text *said, \
		struct berval **out) \
	{ \
		LDAPMessage *answer = NULL; \
		ULONG id = 0, status; \
		(void)own; \
		if (said) \
			*said = NULL; \
		if (out) \
			*out = NULL; \
		if (!ready(ld) || !identity) \
			return LDAP_PARAM_ERROR; \
		status = finish_request(connection_of(ld), ask_extended(connection_of(ld), identity, data, (void **)controls, narrow, &id), &id, &answer); \
		if (answer) \
			ldap_parse_extended_result##letter(ld, answer, said, out, TRUE); \
		return report(connection_of(ld), status); \
	}

EXTENDED(W, FALSE, PWCHAR, LDAPControlW)
EXTENDED(A, TRUE, PCHAR, LDAPControlA)

/* The server hears of it too, and says nothing. */
ULONG __cdecl ldap_abandon(LDAP *ld, ULONG id)
{
	connection *const self = connection_of(ld);
	request *gone;
	draft what;
	ULONG status;
	if (!self)
		return LDAP_PARAM_ERROR;
	EnterCriticalSection(&self->lock);
	if ((gone = request_of(self, id)))
		remove_request(self, gone);
	LeaveCriticalSection(&self->lock);
	if (!gone)
		return report(self, LDAP_PARAM_ERROR);
	if (!(status = begin_request(self, &what, (BYTE)LDAP_ABANDON_CMD))) {
		put_number(&what.to, (BYTE)LDAP_ABANDON_CMD, id);
		status = send_request(self, &what, NULL, FALSE, NULL);
	}
	return report(self, status);
}

ULONG __cdecl ldap_close_extended_op(LDAP *ld, ULONG id) { return ldap_abandon(ld, id); }
