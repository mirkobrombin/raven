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

static void look_through(const book *one, IStorage *folder, const WCHAR *path, page_test test, void *context, listing *out)
{
	IEnumSTATSTG *names;
	STATSTG about;
	if (FAILED(IStorage_EnumElements(folder, 0, NULL, 0, &names)))
		return;
	while (IEnumSTATSTG_Next(names, 1, &about, NULL) == S_OK) {
		WCHAR *const whole = allocate((lstrlenW(path) + lstrlenW(about.pwcsName) + 2) * sizeof *whole);
		if (whole) {
			const WCHAR *const kind = PathFindExtensionW(about.pwcsName);
			lstrcpyW(whole, path);
			lstrcatW(whole, about.pwcsName);
			if (about.type == STGTY_STORAGE) {
				IStorage *inner;
				if (*about.pwcsName != '$' && *about.pwcsName != ':' && SUCCEEDED(IStorage_OpenStorage(folder, about.pwcsName, NULL, STGM_READ | STGM_SHARE_DENY_WRITE, NULL, 0, &inner))) {
					lstrcatW(whole, L"/");
					look_through(one, inner, whole, test, context, out);
					IStorage_Release(inner);
				}
			} else if (!lstrcmpiW(kind, L".htm") || !lstrcmpiW(kind, L".html")) {
				look_at(one, whole, test, context, out);
			}
			release_memory(whole);
		}
		CoTaskMemFree(about.pwcsName);
	}
	IEnumSTATSTG_Release(names);
}

typedef struct {
	const WCHAR *words, *kind;
	BOOL titles_only;
} wanted;

/* Every word, or what stands between quotes, is there. */
static BOOL has_words(const WCHAR *markup, const WCHAR *title, void *context)
{
	const wanted *const asked = context;
	const WCHAR *at = asked->words;
	WCHAR *const text = copy_text(asked->titles_only ? (title ? title : L"") : markup);
	BOOL all = text != NULL, any = FALSE;
	if (text && !asked->titles_only)
		plain_text(text);
	while (all && *(at += StrSpnW(at, L" \t"))) {
		const BOOL quoted = *at == '"';
		const int length = StrCSpnW(at + quoted, quoted ? L"\"" : L" \t\"");
		WCHAR *const word = copy_part(at + quoted, length);
		if (word && *word && lstrcmpiW(word, L"AND")) {
			any = TRUE;
			all = StrStrIW(text, word) != NULL;
		}
		release_memory(word);
		at += quoted + length;
		at += quoted && *at == '"';
	}
	release_memory(text);
	return all && any;
}

/* Whether one name of a list, whose parts semicolons keep apart, is in the other; the spaces around a name do not count. */
static BOOL shares_name(const WCHAR *one, int one_size, const WCHAR *other)
{
	const WCHAR *const end = one + one_size;
	while (one < end) {
		const WCHAR *at = other;
		int size = 0;
		one += StrSpnW(one, L"; \t");
		while (one + size < end && one[size] != ';')
			++size;
		const WCHAR *const next = one + size;
		while (size > 0 && (one[size - 1] == ' ' || one[size - 1] == '\t'))
			--size;
		while (one < end && size > 0 && *(at += StrSpnW(at, L"; \t"))) {
			const WCHAR *const after = at + StrCSpnW(at, L";");
			int own = after - at;
			while (own > 0 && (at[own - 1] == ' ' || at[own - 1] == '\t'))
				--own;
			if (own == size && !StrCmpNIW(at, one, size))
				return TRUE;
			at = after;
		}
		one = next;
	}
	return FALSE;
}

/* A page names what it is linked by in the values of an object: <param name="ALink Name" value="one;two">. */
static BOOL has_link(const WCHAR *markup, const WCHAR *title, void *context)
{
	const wanted *const asked = context;
	const int length = lstrlenW(asked->kind);
	const WCHAR *at = markup;
	while ((at = StrStrIW(at, asked->kind))) {
		const WCHAR *const end = StrChrW(at, '>'), *value = StrStrIW(at, L"value");
		at += length;
		if (!end || !value || value > end || !(value = StrChrW(value, '"')) || value > end)
			continue;
		++value;
		if (shares_name(value, StrCSpnW(value, L"\">"), asked->words))
			return TRUE;
	}
	return FALSE;
}

void find_words(const book *one, const WCHAR *words, BOOL titles_only, listing *out)
{
	wanted asked = {words, NULL, titles_only};
	look_through(one, one->storage, L"", has_words, &asked, out);
}

void find_links(const book *one, const WCHAR *kind, const WCHAR *keywords, listing *out)
{
	wanted asked = {keywords, kind, FALSE};
	look_through(one, one->storage, L"", has_link, &asked, out);
}
