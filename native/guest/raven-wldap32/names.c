/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wldap32 component: the names of entries, as in RFC 4514. */
#include "directory.h"

/* The end of a part of a name: a comma or a semicolon that is neither quoted nor escaped. */
static const char *part_end(const char *at)
{
	BOOL quoted = FALSE;
	for (; *at && (quoted || (*at != ',' && *at != ';')); ++at)
		if (*at == '\\' && at[1])
			++at;
		else if (*at == '"')
			quoted = !quoted;
	return at;
}

static const char *after_type(const char *at, const char *end)
{
	const char *one;
	for (one = at; one < end; ++one)
		if (*one == '=')
			return one + 1;
	return at;
}

static void trim(const char **at, const char **end)
{
	while (*at < *end && **at == ' ')
		++*at;
	while (*end > *at && (*end)[-1] == ' ' && (*end - 1 == *at || (*end)[-2] != '\\'))
		--*end;
}

static void **explode(const void *name, ULONG no_types, BOOL narrow)
{
	char *const text = to_utf8(name, narrow);
	const char *at = text, *end;
	DWORD count = 0;
	void **made;
	if (!text || !*text) {
		give_back(text);
		return NULL;
	}
	for (;; ++count, at = end + 1)
		if (!*(end = part_end(at)))
			break;
	if ((made = make_room((count + 2) * sizeof *made)))
		for (at = text, count = 0;; ++count, at = end + 1) {
			const char *from = at, *to = end = part_end(at);
			trim(&from, &to);
			if (no_types) {
				from = after_type(from, to);
				trim(&from, &to);
			}
			made[count] = to > from ? from_utf8(from, (int)(to - from), narrow) : make_room(sizeof(WCHAR));
			if (!*end)
				break;
		}
	give_back(text);
	return made;
}

PWCHAR *__cdecl ldap_explode_dnW(const PWCHAR name, ULONG no_types) { return (PWCHAR *)explode(name, no_types, FALSE); }
PCHAR *__cdecl ldap_explode_dnA(const PCHAR name, ULONG no_types) { return (PCHAR *)explode(name, no_types, TRUE); }

/* The values of a name without their types, for people to read. */
static void *friendly(const void *name, BOOL narrow)
{
	char *const text = to_utf8(name, narrow), *const made = text ? make_room(lstrlenA(text) * 2 + 1) : NULL;
	const char *at = text, *end;
	char *to = made;
	void *out = NULL;
	if (made) {
		for (;; at = end + 1) {
			const char *from = at, *stop = end = part_end(at);
			trim(&from, &stop);
			from = after_type(from, stop);
			trim(&from, &stop);
			memcpy(to, from, stop - from);
			to += stop - from;
			if (!*end)
				break;
			*to++ = ',';
			*to++ = ' ';
		}
		out = from_utf8(made, -1, narrow);
	}
	give_back(made);
	give_back(text);
	return out;
}

PWCHAR __cdecl ldap_dn2ufnW(const PWCHAR name) { return friendly(name, FALSE); }
PCHAR __cdecl ldap_dn2ufnA(const PCHAR name) { return friendly(name, TRUE); }

/* A friendly name says nothing of the types that it left out, so only what has them still is a name of an entry. */
static ULONG formal(const void *name, void **out, BOOL narrow)
{
	char *text;
	if (!name || !out)
		return LDAP_PARAM_ERROR;
	if (!(text = to_utf8(name, narrow)))
		return LDAP_NO_MEMORY;
	*out = from_utf8(text, -1, narrow);
	give_back(text);
	return *out ? LDAP_SUCCESS : LDAP_NO_MEMORY;
}

ULONG __cdecl ldap_ufn2dnW(const PWCHAR name, PWCHAR *out) { return formal(name, (void **)out, FALSE); }
ULONG __cdecl ldap_ufn2dnA(const PCHAR name, PCHAR *out) { return formal(name, (void **)out, TRUE); }
