/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hhctrl component: looking through the pages of a book. */
#include "hhctrl.h"

typedef BOOL (*page_test)(const WCHAR *markup, const WCHAR *title, void *context);

/* The words of a page without its markup, in place. */
static void plain_text(WCHAR *text)
{
	WCHAR *to = text;
	while (*text) {
		if (*text != '<') {
			*to++ = *text++;
			continue;
		}
		if (!StrCmpNIW(text, L"<script", 7) || !StrCmpNIW(text, L"<style", 6)) {
			WCHAR *const over = StrStrIW(text, text[2] == 'c' || text[2] == 'C' ? L"</script" : L"</style");
			text = over ? over : text + lstrlenW(text);
		}
		text += StrCSpnW(text, L">");
		text += *text == '>';
		*to++ = ' ';
	}
	*to = 0;
}

static WCHAR *title_of(const WCHAR *markup)
{
	const WCHAR *start = StrStrIW(markup, L"<title");
	const WCHAR *end = start ? StrStrIW(start, L"</title") : NULL;
	if (!end || !(start = StrChrW(start, '>')) || start > end)
		return NULL;
	++start;
	start += StrSpnW(start, L" \t\r\n");
	while (end > start && (end[-1] == ' ' || end[-1] == '\r' || end[-1] == '\n' || end[-1] == '\t'))
		--end;
	return copy_part(start, end - start);
}

static void add_found(listing *out, const WCHAR *title, const WCHAR *page)
{
	const int length = lstrlenW(page);
	entry one = {0}, *grown;
	if (!(out->count & 63)) {
		if (!(grown = resize(out->entries, (out->count + 64) * sizeof *grown)))
			return;
		out->entries = grown;
	}
	one.name = copy_text(title && *title ? title : page);
	if ((one.pages = allocate((length + 2) * sizeof *one.pages)))
		lstrcpyW(one.pages, page);
	if (!one.name || !one.pages) {
		release_memory(one.name);
		release_memory(one.pages);
		return;
	}
	out->entries[out->count++] = one;
}

static void look_at(const book *one, const WCHAR *path, page_test test, void *context, listing *out)
{
	char *const bytes = read_part(one, path, NULL);
	WCHAR *const markup = bytes ? widen(bytes, -1, one->code_page) : NULL;
	WCHAR *const title = markup ? title_of(markup) : NULL;
	if (markup && test(markup, title, context))
		add_found(out, title, path);
	release_memory(title);
	release_memory(markup);
	release_memory(bytes);
}
