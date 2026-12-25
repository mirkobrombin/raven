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

/* The width, the style or the color among the words of a border, which come in any order. */
static WCHAR *border_word(const WCHAR *value, const WCHAR *what)
{
	static const WCHAR *const widths[] = {L"thin", L"medium", L"thick"};
	static const WCHAR *const styles[] = {L"none", L"hidden", L"dotted", L"dashed", L"solid", L"double", L"groove", L"ridge", L"inset", L"outset"};
	const WCHAR *at = value;
	while (*(at += StrSpnW(at, L" \t\r\n"))) {
		const WCHAR *kind = L"color";
		const int length = word_length(at);
		int index;
		if (StrChrW(L"0123456789.", *at))
			kind = L"width";
		for (index = 0; index < ARRAYSIZE(widths); ++index)
			if (length == lstrlenW(widths[index]) && !StrCmpNIW(at, widths[index], length))
				kind = L"width";
		for (index = 0; index < ARRAYSIZE(styles); ++index)
			if (length == lstrlenW(styles[index]) && !StrCmpNIW(at, styles[index], length))
				kind = L"style";
		if (!lstrcmpW(kind, what))
			return copy_part(at, length);
		at += length;
	}
	return NULL;
}

/* What a declaration that stands for several properties, such as "border: 2px solid", says of one of them. */
static WCHAR *share_of(const WCHAR *declarations, const declaration *one, const WCHAR *property)
{
	static const WCHAR *const sides[] = {L"top", L"right", L"bottom", L"left"};
	const WCHAR *const rest = StrChrW(property, '-');
	const int length = rest ? (int)(rest - property) : 0;
	WCHAR family[8], group[32], *value, *made = NULL;
	const WCHAR *word = rest ? rest + 1 : NULL;
	int side;
	if (!rest || length >= ARRAYSIZE(family) || one->name_length < length)
		return NULL;
	lstrcpynW(family, property, length + 1);
	if (lstrcmpW(family, L"margin") && lstrcmpW(family, L"padding") && lstrcmpW(family, L"border"))
		return NULL;
	for (side = 0; side < 4 && StrCmpNW(word, sides[side], lstrlenW(sides[side])); ++side)
		;
	if (!(value = copy_part(declarations + one->value, one->value_length)))
		return NULL;
	if (lstrcmpW(family, L"border")) {
		if (side < 4 && !lstrcmpW(word, sides[side]) && is_named(declarations, one, family))
			made = side_of(value, side);
	} else if (side < 4) {
		const WCHAR *const what = word[lstrlenW(sides[side])] ? word + lstrlenW(sides[side]) + 1 : NULL;
		wsprintfW(group, L"border-%s", sides[side]);
		if (is_named(declarations, one, L"border"))
			made = what ? border_word(value, what) : copy_text(value);
		else if (what && is_named(declarations, one, group))
			made = border_word(value, what);
		else if (what && lstrlenW(what) < 16 && (wsprintfW(group, L"border-%s", what), is_named(declarations, one, group)))
			made = side_of(value, side);
	} else if (is_named(declarations, one, L"border")) {
		made = border_word(value, word);
	}
	release_memory(value);
	return made;
}

/* The last of several counts, whether it names the property or a group that has it. */
WCHAR *style_value(const WCHAR *declarations, const WCHAR *property)
{
	declaration one;
	WCHAR *found = NULL;
	int at = 0;
	while (declarations && next_declaration(declarations, &at, &one)) {
		WCHAR *const value = is_named(declarations, &one, property) ? copy_part(declarations + one.value, one.value_length) :
			share_of(declarations, &one, property);
		if (value) {
			release_memory(found);
			found = value;
		}
	}
	return found;
}
