/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wldap32 component: the other servers that a directory sends its clients to. */
#include "directory.h"

typedef struct {
	/* All in UTF-8; the name is NULL when the address leaves it out. */
	char *host, *name;
	ULONG port, scope;
	BOOL secure, has_scope;
} place;

/* ---- addresses as in RFC 4516 ---- */

static int digit(char one)
{
	return one >= '0' && one <= '9' ? one - '0' : one >= 'a' && one <= 'f' ? one - 'a' + 10 : one >= 'A' && one <= 'F' ? one - 'A' + 10 : -1;
}

static char *decoded(const char *from, const char *to)
{
	char *const made = make_room(to - from + 1), *at = made;
	while (made && from < to)
		if (*from == '%' && to - from > 2 && digit(from[1]) >= 0 && digit(from[2]) >= 0) {
			*at++ = (char)(digit(from[1]) << 4 | digit(from[2]));
			from += 3;
		} else {
			*at++ = *from++;
		}
	return made;
}

static const char *up_to(const char *at, const char *end, char stop)
{
	while (at < end && *at != stop)
		++at;
	return at;
}

static BOOL begins(const char *text, const char *end, const char *with)
{
	const int size = lstrlenA(with);
	return end - text >= size && CompareStringA(LOCALE_INVARIANT, NORM_IGNORECASE, text, size, with, size) == CSTR_EQUAL;
}

static BOOL read_place(const part *from, place *out)
{
	const char *at = (const char *)from->at, *const end = (const char *)from->end, *stop, *port;
	memset(out, 0, sizeof *out);
	if (begins(at, end, "ldaps://"))
		out->secure = TRUE;
	else if (!begins(at, end, "ldap://"))
		return FALSE;
	at += out->secure ? 8 : 7;
	stop = up_to(at, end, '/');
	port = stop;
	while (port > at && port[-1] >= '0' && port[-1] <= '9')
		--port;
	if (port > at && port[-1] == ':' && port < stop) {
		const char *one;
		for (one = port; one < stop; ++one)
			out->port = out->port * 10 + (*one - '0');
		--port;
	} else {
		port = stop;
		out->port = out->secure ? LDAP_SSL_PORT : LDAP_PORT;
	}
	out->host = decoded(at, port);
	if (stop < end) {
		at = stop + 1;
		stop = up_to(at, end, '?');
		if (stop > at)
			out->name = decoded(at, stop);
		/* The attributes come next, and then the scope. */
		if (stop < end && (stop = up_to(stop + 1, end, '?')) < end) {
			at = stop + 1;
			out->has_scope = at < end && *at != '?';
			out->scope = begins(at, end, "one") ? LDAP_SCOPE_ONELEVEL : begins(at, end, "sub") ? LDAP_SCOPE_SUBTREE : LDAP_SCOPE_BASE;
		}
	}
	return out->host && *out->host;
}

static void drop_place(place *gone)
{
	give_back(gone->host);
	give_back(gone->name);
}

/* ---- connections to them ---- */

static BOOL same_host(const connection *one, const place *where)
{
	return one->port == where->port && one->secure == where->secure && !lstrcmpiA(one->hosts, where->host);
}

/* A connection of the program, one that is open already, or a new one with the account of the first. */
static connection *connect_to(connection *self, const place *where, BOOL *given)
{
	WCHAR *const name = from_utf8(where->name ? where->name : "", -1, FALSE);
	connection *one;
	LDAP *offered = NULL;
	ULONG status;
	*given = FALSE;
	if (self->callbacks.QueryForConnection && !self->callbacks.QueryForConnection(&self->public, &self->public, name, where->host, where->port,
		self->identity, NULL, &offered) && offered) {
		give_back(name);
		*given = TRUE;
		return connection_of(offered);
	}
	EnterCriticalSection(&self->lock);
	for (one = self->others; one && !same_host(one, where); one = one->next)
		;
	LeaveCriticalSection(&self->lock);
	if (one || !(one = new_connection(where->host, where->port, where->secure))) {
		give_back(name);
		return one;
	}
	one->hops = self->hops + 1;
	one->public.ld_version = self->public.ld_version;
	one->public.ld_deref = self->public.ld_deref;
	one->public.ld_options = self->public.ld_options;
	one->public.ld_refhoplimit = self->public.ld_refhoplimit;
	one->signs = self->signs;
	one->seals = self->seals;
	one->callbacks = self->callbacks;
	one->asks_certificate = self->asks_certificate;
	one->checks_certificate = self->checks_certificate;
	status = open_wire(one, 10000);
	/* A password goes to another server only in the same way as to the first. */
	if (!status && self->bound && (one->secure || !self->tls.works || self->method != LDAP_AUTH_SIMPLE))
		status = bind_as(one, self->user, self->password, self->method, self->identity);
	if (self->callbacks.NotifyRoutine)
		self->callbacks.NotifyRoutine(&self->public, &self->public, name, where->host, status ? NULL : &one->public, where->port, self->identity, NULL, status);
	give_back(name);
	if (status) {
		release_connection(one);
		return NULL;
	}
	EnterCriticalSection(&self->lock);
	one->next = self->others;
	self->others = one;
	LeaveCriticalSection(&self->lock);
	return one;
}

/* ---- asking ---- */

static LDAPMessage *ask_there(connection *self, const place *where, const request *what, BOOL reference)
{
	BOOL given;
	connection *const there = connect_to(self, where, &given);
	const struct l_timeval limit = {self->public.ld_timelimit ? (LONG)self->public.ld_timelimit : 120, 0};
	const char *const name = where->name ? where->name : what->target;
	LDAPMessage *answer = NULL;
	draft again;
	ULONG id = 0;
	if (!there)
		return NULL;
	if (!begin_request(there, &again, what->tag)) {
		put_target(&again, copy_bytes(name, lstrlenA(name)), where->has_scope ? where->scope :
			reference && what->scope == LDAP_SCOPE_ONELEVEL ? LDAP_SCOPE_BASE : what->scope);
		put_raw(&again.to, what->rest, what->rest_size);
		if (!send_request(there, &again, NULL, FALSE, &id) && (take_result(there, id, LDAP_MSG_ALL, &limit, &answer), !answer))
			ldap_abandon(&there->public, id);
	}
	if (given && self->callbacks.DereferenceRoutine)
		self->callbacks.DereferenceRoutine(&self->public, &there->public);
	return answer;
}

static BOOL is_final(const LDAPMessage *one)
{
	return one->lm_msgtype != LDAP_RES_SEARCH_ENTRY && one->lm_msgtype != LDAP_RES_REFERRAL && one->lm_msgtype != 0x79;
}
