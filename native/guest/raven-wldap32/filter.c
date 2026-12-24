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

/* "attribute:dn:rule:=value", in which only the value has to be there. */
static BOOL put_extensible(reading *self, const char *name, DWORD length)
{
	const DWORD whole = begin(self->to, LDAP_FILTER_EXTENSIBLE);
	DWORD first = 0, from;
	BOOL whole_name = FALSE;
	const char *rule = NULL;
	DWORD rule_length = 0;
	while (first < length && name[first] != ':')
		++first;
	for (from = first; from < length;) {
		DWORD to = ++from;
		while (to < length && name[to] != ':')
			++to;
		if (to - from == 2 && (name[from] | 32) == 'd' && (name[from + 1] | 32) == 'n')
			whole_name = TRUE;
		else if (to > from) {
			rule = name + from;
			rule_length = to - from;
		}
		from = to;
	}
	if (rule)
		put_bytes(self->to, 0x81, rule, rule_length);
	if (first)
		put_bytes(self->to, 0x82, name, first);
	if ((!rule && !first) || !put_value(self, 0x83))
		return FALSE;
	if (whole_name)
		put_flag(self->to, 0x84, TRUE);
	end(self->to, whole);
	return TRUE;
}

static BOOL put_item(reading *self)
{
	const char *const name = self->at;
	DWORD length = 0, whole;
	BYTE kind = LDAP_FILTER_EQUALITY;
	while (name[length] && name[length] != '=' && name[length] != '(' && name[length] != ')')
		++length;
	if (name[length] != '=' || !length)
		return FALSE;
	self->at += length + 1;
	switch (name[length - 1]) {
	case '~': kind = LDAP_FILTER_APPROX; --length; break;
	case '>': kind = LDAP_FILTER_GE; --length; break;
	case '<': kind = LDAP_FILTER_LE; --length; break;
	case ':': return put_extensible(self, name, length - 1);
	}
	while (length && name[length - 1] == ' ')
		--length;
	if (!length)
		return FALSE;
	if (kind == LDAP_FILTER_EQUALITY && *self->at == '*' && (!self->at[1] || self->at[1] == ')')) {
		++self->at;
		put_bytes(self->to, LDAP_FILTER_PRESENT, name, length);
		return TRUE;
	}
	if (has_star(self->at)) {
		if (kind != LDAP_FILTER_EQUALITY)
			return FALSE;
		kind = LDAP_FILTER_SUBSTRINGS;
	}
	whole = begin(self->to, kind);
	put_bytes(self->to, OCTETS_TAG, name, length);
	if (!(kind == LDAP_FILTER_SUBSTRINGS ? put_pieces(self) : put_value(self, OCTETS_TAG)))
		return FALSE;
	end(self->to, whole);
	return TRUE;
}

static BOOL put_one(reading *self)
{
	BYTE kind;
	DWORD whole, count = 0;
	skip_spaces(self);
	if (*self->at != '(' || ++self->depth > 128)
		return FALSE;
	++self->at;
	skip_spaces(self);
	kind = *self->at == '&' ? LDAP_FILTER_AND : *self->at == '|' ? LDAP_FILTER_OR : *self->at == '!' ? LDAP_FILTER_NOT : 0;
	if (!kind) {
		if (!put_item(self))
			return FALSE;
	} else {
		++self->at;
		whole = begin(self->to, kind);
		for (skip_spaces(self); *self->at == '('; skip_spaces(self), ++count)
			if (!put_one(self))
				return FALSE;
		if (kind == LDAP_FILTER_NOT && count != 1)
			return FALSE;
		end(self->to, whole);
	}
	skip_spaces(self);
	--self->depth;
	return *self->at == ')' && (++self->at, TRUE);
}

/* A filter without parentheses around it is one item. */
BOOL put_filter(writer *to, const char *text)
{
	reading self = {text, to, 0};
	skip_spaces(&self);
	if (!*self.at)
		return FALSE;
	if (*self.at == '(' ? !put_one(&self) : !put_item(&self))
		return FALSE;
	skip_spaces(&self);
	return !*self.at && !to->failed;
}

static ULONG check(LDAP *ld, const void *filter, BOOL narrow)
{
	char *const text = to_utf8(filter, narrow);
	writer to = {0};
	const BOOL good = text && put_filter(&to, text);
	drop_writer(&to);
	give_back(text);
	return report(connection_of(ld), !ld ? LDAP_PARAM_ERROR : good ? LDAP_SUCCESS : LDAP_FILTER_ERROR);
}

ULONG __cdecl ldap_check_filterW(LDAP *ld, PWCHAR filter) { return check(ld, filter, FALSE); }
ULONG __cdecl ldap_check_filterA(LDAP *ld, PCHAR filter) { return check(ld, filter, TRUE); }

/* Bytes as a filter may hold them; without room for them, the size that they need. */
static ULONG escape(const BYTE *from, ULONG size, void *out, ULONG room, BOOL narrow)
{
	static const char digits[] = "0123456789abcdef";
	const ULONG unit = narrow ? 1 : sizeof(WCHAR);
	ULONG at, count = 0, needed = 1;
	if (!from && size)
		return LDAP_PARAM_ERROR;
#define ESCAPED(one) ((one) < 0x20 || (one) > 0x7e || (one) == '*' || (one) == '(' || (one) == ')' || (one) == '\\')
	for (at = 0; at < size; ++at)
		needed += ESCAPED(from[at]) ? 3 : 1;
	if (!out)
		return needed * unit;
	if (room < needed * unit)
		return LDAP_MORE_RESULTS_TO_RETURN;
	for (at = 0; at < size; ++at) {
		const char text[3] = {ESCAPED(from[at]) ? '\\' : (char)from[at], digits[from[at] >> 4], digits[from[at] & 15]};
		const ULONG length = ESCAPED(from[at]) ? 3 : 1;
		ULONG index;
		for (index = 0; index < length; ++index, ++count)
			if (narrow)
				((char *)out)[count] = text[index];
			else
				((WCHAR *)out)[count] = text[index];
	}
#undef ESCAPED
	if (narrow)
		((char *)out)[count] = 0;
	else
		((WCHAR *)out)[count] = 0;
	return LDAP_SUCCESS;
}

ULONG __cdecl ldap_escape_filter_elementW(PCHAR from, ULONG size, PWCHAR out, ULONG room) { return escape((const BYTE *)from, size, out, room, FALSE); }
ULONG __cdecl ldap_escape_filter_elementA(PCHAR from, ULONG size, PCHAR out, ULONG room) { return escape((const BYTE *)from, size, out, room, TRUE); }
