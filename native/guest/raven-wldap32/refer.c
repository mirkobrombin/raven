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
