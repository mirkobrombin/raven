/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wldap32 component: the filters of searches, which are written as in RFC 4515. */
#include "directory.h"

typedef struct {
	const char *at;
	writer *to;
	DWORD depth;
} reading;

static int digit(char one)
{
	return one >= '0' && one <= '9' ? one - '0' : one >= 'a' && one <= 'f' ? one - 'a' + 10 : one >= 'A' && one <= 'F' ? one - 'A' + 10 : -1;
}

static void skip_spaces(reading *self)
{
	while (*self->at == ' ')
		++self->at;
}

/* Takes a value up to a star or its end, in which a byte may be written as a backslash and two digits. */
static BOOL put_value(reading *self, BYTE tag)
{
	const char *at = self->at;
	char *made;
	DWORD size = 0;
	while (*at && *at != ')' && *at != '*')
		at += *at == '\\' && at[1] ? 2 : 1;
	if (!(made = make_room(at - self->at + 1)))
		return FALSE;
	while (self->at < at)
		if (*self->at != '\\') {
			made[size++] = *self->at++;
		} else if (digit(self->at[1]) >= 0 && digit(self->at[2]) >= 0) {
			made[size++] = (char)(digit(self->at[1]) << 4 | digit(self->at[2]));
			self->at += 3;
		} else {
			/* As the second version of LDAP had it: what follows the backslash means itself. */
			made[size++] = self->at[1];
			self->at += 2;
		}
	put_bytes(self->to, tag, made, size);
	give_back(made);
	return TRUE;
}

/* The parts of "a*b*c", after the attribute. */
static BOOL put_pieces(reading *self)
{
	const DWORD list = begin(self->to, SEQUENCE_TAG);
	BOOL first = TRUE;
	for (;;) {
		const char *at = self->at;
		BOOL star;
		while (*at && *at != ')' && *at != '*')
			at += *at == '\\' && at[1] ? 2 : 1;
		star = *at == '*';
		if (at > self->at && !put_value(self, first ? LDAP_SUBSTRING_INITIAL : star ? LDAP_SUBSTRING_ANY : LDAP_SUBSTRING_FINAL))
			return FALSE;
		if (!star)
			break;
		++self->at;
		first = FALSE;
	}
	end(self->to, list);
	return TRUE;
}

static BOOL has_star(const char *at)
{
	while (*at && *at != ')' && *at != '*')
		at += *at == '\\' && at[1] ? 2 : 1;
	return *at == '*';
}
