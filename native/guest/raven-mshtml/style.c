/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: styles as objects: those of an element, those that it came to have, and those of the rules of a sheet. */
#include "page.h"

/* ---- declarations ---- */

typedef struct {
	int name, name_length, value, value_length, end;
} declaration;

/* The next "name: value" of a list, from a place in it. */
static BOOL next_declaration(const WCHAR *text, int *at, declaration *out)
{
	int place = *at, inside = 0;
	WCHAR quote = 0;
	while (text[place] == ';' || StrChrW(L" \t\r\n", text[place] ? text[place] : 'x'))
		++place;
	if (!text[place])
		return FALSE;
	out->name = place;
	out->value = 0;
	for (; text[place] && (quote || inside || text[place] != ';'); ++place) {
		if (quote)
			quote = text[place] == quote ? 0 : quote;
		else if (text[place] == '"' || text[place] == '\'')
			quote = text[place];
		else if (text[place] == '(')
			++inside;
		else if (text[place] == ')' && inside)
			--inside;
		else if (text[place] == ':' && !out->value)
			out->value = place + 1;
	}
	out->end = text[place] ? place + 1 : place;
	*at = out->end;
	if (!out->value)
		out->value = place;
	out->name_length = out->value - out->name - (out->value != place || (place && text[place - 1] == ':'));
	while (out->name_length > 0 && StrChrW(L" \t\r\n", text[out->name + out->name_length - 1]))
		--out->name_length;
	while (out->value < place && StrChrW(L" \t\r\n", text[out->value]))
		++out->value;
	out->value_length = place - out->value;
	while (out->value_length > 0 && StrChrW(L" \t\r\n", text[out->value + out->value_length - 1]))
		--out->value_length;
	return TRUE;
}

static BOOL is_named(const WCHAR *text, const declaration *one, const WCHAR *name)
{
	return one->name_length == lstrlenW(name) && !StrCmpNIW(text + one->name, name, one->name_length);
}

/* How long the word at the start of a value is; one such as rgb(1, 2, 3) has spaces of its own. */
static int word_length(const WCHAR *at)
{
	int length = 0, inside = 0;
	for (; at[length] && (inside > 0 || !StrChrW(L" \t\r\n", at[length])); ++length)
		inside += at[length] == '(' ? 1 : at[length] == ')' ? -1 : 0;
	return length;
}

/* The part of "1px 2px" that a side takes: top, right, bottom, left. */
static WCHAR *side_of(const WCHAR *value, int side)
{
	int starts[4], lengths[4], count = 0;
	static const char order[4][4] = {{0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
	const WCHAR *at = value;
	while (count < 4 && *(at += StrSpnW(at, L" \t"))) {
		starts[count] = (int)(at - value);
		lengths[count] = word_length(at);
		at += lengths[count++];
	}
	return count ? copy_part(value + starts[(int)order[count - 1][side]], lengths[(int)order[count - 1][side]]) : NULL;
}
