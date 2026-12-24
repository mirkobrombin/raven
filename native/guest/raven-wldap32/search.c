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

SEARCHES(W, FALSE, PWCHAR, LDAPControlW)
SEARCHES(A, TRUE, PCHAR, LDAPControlA)

/* ---- page by page ---- */

struct ldapsearch {
	char *base, *filter;
	char **attributes;
	ULONG scope, only_names, time, most, id, total;
	/* The controls of the program in UTF-8, with places for those of the pages and of the order. */
	LDAPControlA **controls, *order;
	DWORD control_count;
	struct berval *cookie;
	BOOL began;
};

/* The code page of the program would lose letters, so texts stay in UTF-16 between the calls. */
static void *kept(const void *text, BOOL narrow)
{
	char *const made = text ? to_utf8(text, narrow) : NULL;
	void *const wide = made ? from_utf8(made, -1, FALSE) : NULL;
	give_back(made);
	return wide;
}

ULONG __cdecl ldap_search_abandon_page(PLDAP ld, PLDAPSearch search)
{
	if (!ld || !search)
		return LDAP_PARAM_ERROR;
	if (search->id)
		ldap_abandon(ld, search->id);
	give_back(search->base);
	give_back(search->filter);
	free_list((void **)search->attributes);
	free_controls((void **)search->controls);
	ber_bvfree(search->cookie);
	give_back(search);
	return LDAP_SUCCESS;
}

static PLDAPSearch begin_pages(LDAP *ld, const void *base, ULONG scope, const void *filter, void *const *attributes, ULONG only_names,
	void *const *controls, ULONG time, ULONG most, PLDAPSortKeyW *order, BOOL narrow)
{
	const DWORD names = list_length(attributes), count = list_length(controls);
	struct ldapsearch *const made = ld ? make_room(sizeof *made) : NULL;
	DWORD index;
	if (!made || !(made->attributes = make_room((names + 1) * sizeof(char *))) || !(made->controls = make_room((count + 3) * sizeof(void *)))) {
		if (made)
			ldap_search_abandon_page(ld, made);
		report(connection_of(ld), ld ? LDAP_NO_MEMORY : LDAP_PARAM_ERROR);
		return NULL;
	}
	made->base = kept(base, narrow);
	made->filter = kept(filter, narrow);
	for (index = 0; index < names; ++index)
		made->attributes[index] = kept(attributes[index], narrow);
	if (!names) {
		give_back(made->attributes);
		made->attributes = NULL;
	}
	for (index = 0; index < count; ++index) {
		const LDAPControlA *const one = controls[index];
		char *const identity = to_utf8(one->ldctl_oid, narrow);
		writer value = {0};
		put_raw(&value, one->ldctl_value.bv_val, one->ldctl_value.bv_len);
		made->controls[index] = new_control(identity, one->ldctl_value.bv_val ? &value : NULL, one->ldctl_iscritical, FALSE);
		drop_writer(&value);
		give_back(identity);
	}
	made->control_count = count;
	if (order && !(narrow ? ldap_create_sort_controlA(ld, (PLDAPSortKeyA *)order, TRUE, &made->order) :
		ldap_create_sort_controlW(ld, order, TRUE, (LDAPControlW **)&made->order))) {
		/* Of either width, what matters is its value. */
		writer value = {0};
		put_raw(&value, made->order->ldctl_value.bv_val, made->order->ldctl_value.bv_len);
		made->controls[made->control_count++] = new_control(LDAP_SERVER_SORT_OID, &value, TRUE, FALSE);
		drop_writer(&value);
		free_control(made->order);
	}
	made->scope = scope;
	made->only_names = only_names;
	made->time = time;
	made->most = most;
	report(connection_of(ld), LDAP_SUCCESS);
	return made;
}

PLDAPSearch __cdecl ldap_search_init_pageW(PLDAP ld, const PWCHAR base, ULONG scope, const PWCHAR filter, PWCHAR attributes[], ULONG only_names,
	PLDAPControlW *controls, PLDAPControlW *own, ULONG time, ULONG most, PLDAPSortKeyW *order)
{
	(void)own;
	return begin_pages(ld, base, scope, filter, (void **)attributes, only_names, (void **)controls, time, most, order, FALSE);
}
