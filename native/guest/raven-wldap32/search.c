/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wldap32 component: searches, whole and page by page. */
#include "directory.h"

static ULONG ask_search(connection *self, const void *base, ULONG scope, const void *filter, void *const *attributes, ULONG only_names,
	void *const *controls, BOOL narrow, ULONG time, ULONG most, ULONG *id)
{
	char *const text = filter ? to_utf8(filter, narrow) : NULL;
	draft what;
	DWORD list;
	ULONG status;
	if (scope > LDAP_SCOPE_SUBTREE) {
		give_back(text);
		return LDAP_PARAM_ERROR;
	}
	if ((status = begin_request(self, &what, (BYTE)LDAP_SEARCH_CMD))) {
		give_back(text);
		return status;
	}
	put_target(&what, base ? to_utf8(base, narrow) : make_room(1), scope);
	put_number(&what.to, ENUM_TAG, self->public.ld_deref);
	put_number(&what.to, INTEGER_TAG, most ? most : self->public.ld_sizelimit);
	put_number(&what.to, INTEGER_TAG, time ? time : self->public.ld_timelimit);
	put_flag(&what.to, BOOLEAN_TAG, only_names);
	if (!put_filter(&what.to, text && *text ? text : "(objectClass=*)")) {
		give_back(text);
		give_back(what.target);
		drop_writer(&what.to);
		return LDAP_FILTER_ERROR;
	}
	give_back(text);
	list = begin(&what.to, SEQUENCE_TAG);
	for (; attributes && *attributes; ++attributes) {
		char *const name = to_utf8(*attributes, narrow);
		put_text(&what.to, OCTETS_TAG, name);
		give_back(name);
	}
	end(&what.to, list);
	return send_request(self, &what, controls, narrow, id);
}

/* ---- whole ---- */

static ULONG wait_search(connection *self, ULONG status, const ULONG *id, const struct l_timeval *timeout, LDAPMessage **out)
{
	ULONG type;
	*out = NULL;
	if (status)
		return report(self, status);
	type = take_result(self, *id, LDAP_MSG_ALL, timeout, out);
	if (type == 0) {
		ldap_abandon(&self->public, *id);
		return report(self, LDAP_TIMEOUT);
	}
	return type == ~0u ? self->public.ld_errno : ldap_result2error(&self->public, *out, FALSE);
}

#define SEARCHES(letter, narrow, text, control) \
	ULONG __cdecl ldap_search##letter(LDAP *ld, const text base, ULONG scope, const text filter, text attributes[], ULONG only_names) \
	{ \
		ULONG id = 0; \
		connection *const self = connection_of(ld); \
		return self ? number_or_error(self, ask_search(self, base, scope, filter, (void **)attributes, only_names, NULL, narrow, 0, 0, &id), &id) : ~0u; \
	} \
	ULONG __cdecl ldap_search_st##letter(LDAP *ld, const text base, ULONG scope, const text filter, text attributes[], ULONG only_names, \
		struct l_timeval *timeout, LDAPMessage **out) \
	{ \
		ULONG id = 0; \
		connection *const self = connection_of(ld); \
		return self && out ? wait_search(self, ask_search(self, base, scope, filter, (void **)attributes, only_names, NULL, narrow, \
			timeout ? max(timeout->tv_sec, 1) : 0, 0, &id), &id, timeout, out) : LDAP_PARAM_ERROR; \
	} \
	ULONG __cdecl ldap_search_s##letter(LDAP *ld, const text base, ULONG scope, const text filter, text attributes[], ULONG only_names, LDAPMessage **out) \
	{ \
		return ldap_search_st##letter(ld, base, scope, filter, attributes, only_names, NULL, out); \
	} \
	ULONG __cdecl ldap_search_ext##letter(LDAP *ld, const text base, ULONG scope, const text filter, text attributes[], ULONG only_names, \
		control **controls, control **own, ULONG time, ULONG most, ULONG *id) \
	{ \
		connection *const self = connection_of(ld); \
		(void)own; \
		return self && id ? report(self, ask_search(self, base, scope, filter, (void **)attributes, only_names, (void **)controls, narrow, time, most, id)) : \
			LDAP_PARAM_ERROR; \
	} \
	ULONG __cdecl ldap_search_ext_s##letter(LDAP *ld, const text base, ULONG scope, const text filter, text attributes[], ULONG only_names, \
		control **controls, control **own, struct l_timeval *timeout, ULONG most, LDAPMessage **out) \
	{ \
		ULONG id = 0; \
		connection *const self = connection_of(ld); \
		(void)own; \
		return self && out ? wait_search(self, ask_search(self, base, scope, filter, (void **)attributes, only_names, (void **)controls, narrow, \
			timeout ? max(timeout->tv_sec, 1) : 0, most, &id), &id, timeout, out) : LDAP_PARAM_ERROR; \
	}
