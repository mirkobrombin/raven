/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hnetcfg component: one rule, its place in the registry and the list of all of them. */
#include "hnetcfg.h"

static void rule_end(thing *base)
{
	rule *const self = (rule *)base;
	int index;
	for (index = 0; index < RULE_TEXTS; ++index)
		SysFreeString(self->texts[index]);
	VariantClear(&self->interfaces);
}

/* ---- as text ---- */

typedef struct {
	WCHAR *text;
	SIZE_T size, room;
} writer;

static void put(writer *out, const WCHAR *text)
{
	const SIZE_T size = lstrlenW(text);
	if (out->size + size + 1 > out->room) {
		const SIZE_T room = (out->size + size + 1) * 2;
		WCHAR *const made = allocate(room * sizeof *made);
		if (!made)
			return;
		if (out->text)
			lstrcpyW(made, out->text);
		release_memory(out->text);
		out->text = made;
		out->room = room;
	}
	lstrcpyW(out->text + out->size, text);
	out->size += size;
}

static void put_field(writer *out, const WCHAR *name, const WCHAR *value)
{
	if (!value || !*value)
		return;
	put(out, name);
	put(out, L"=");
	put(out, value);
	put(out, L"|");
}

static void put_number(writer *out, const WCHAR *name, LONG value)
{
	WCHAR text[16];
	wsprintfW(text, L"%d", value);
	put_field(out, name, text);
}

/* Each part of a list between commas is a field of its own. */
static void put_list(writer *out, const WCHAR *name, const WCHAR *ranges, const WCHAR *list)
{
	while (list && *list) {
		const int size = StrCSpnW(list, L",");
		WCHAR *const part = StrDupW(list);
		if (part) {
			part[size] = 0;
			StrTrimW(part, L" ");
			if (lstrcmpW(part, L"*"))
				put_field(out, StrChrW(part, '-') && !StrChrW(part, ':') ? ranges : name, part);
			LocalFree(part);
		}
		list += size + (list[size] == ',');
	}
}
