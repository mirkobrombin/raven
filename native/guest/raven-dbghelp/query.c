/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dbghelp.h"
#include "../raven-crt/undecorate.h"

/* Symbols and source lines, asked for by address, by name or one after the other. */

enum { ADDED = 0x1000, ADDED_INDEX = 0x80000000 };

/* The expressions of names: * for any letters, ? for one, a set in brackets, # for the letter before it any number of times and + for at
 * least once; a backslash takes the meaning off the next. */
static BOOL match_one(const char **mask, char letter, int sensitive)
{
	const char *at = *mask;
	BOOL found = FALSE;
	const char wanted[2] = {letter, 0};
	if (*at == '[') {
		for (++at; *at && *at != ']'; ++at) {
			if (at[1] == '-' && at[2] && at[2] != ']') {
				found |= letter >= at[0] && letter <= at[2];
				at += 2;
			} else
				found |= same_text((const char[]){*at, 0}, wanted, sensitive);
		}
		*mask = *at ? at + 1 : at;
		return found && letter;
	}
	if (*at == '\\' && at[1])
		++at;
	else if (*at == '?') {
		*mask = at + 1;
		return letter != 0;
	}
	*mask = at + 1;
	return letter && same_text((const char[]){*at, 0}, wanted, sensitive);
}

BOOL match_text(const char *text, const char *mask, int sensitive)
{
	while (*mask) {
		if (*mask == '*') {
			while (*mask == '*')
				++mask;
			for (;; ++text) {
				if (match_text(text, mask, sensitive))
					return TRUE;
				if (!*text)
					return FALSE;
			}
		}
		const char *next = mask;
		const BOOL same = match_one(&next, *text, sensitive);
		if (*next == '#' || *next == '+') {
			const BOOL needed = *next == '+';
			if (needed && !same)
				return FALSE;
			for (int count = 0;; ++count) {
				if ((count || !needed) && match_text(text, next + 1, sensitive))
					return TRUE;
				const char *again = mask;
				if (!match_one(&again, *text, sensitive))
					return FALSE;
				++text;
			}
		}
		if (!same)
			return FALSE;
		mask = next;
		++text;
	}
	return !*text;
}

API(BOOL) SymMatchString(PCSTR text, PCSTR mask, WINBOOL sensitive)
{
	return text && mask ? match_text(text, mask, sensitive) : set_error(ERROR_INVALID_HANDLE);
}

API(BOOL) SymMatchStringA(PCSTR text, PCSTR mask, WINBOOL sensitive) { return SymMatchString(text, mask, sensitive); }

API(BOOL) SymMatchStringW(PCWSTR text, PCWSTR mask, WINBOOL sensitive)
{
	char narrow[1024], pattern[1024];
	if (!text || !mask)
		return set_error(ERROR_INVALID_HANDLE);
	to_ansi(narrow, sizeof narrow, text);
	to_ansi(pattern, sizeof pattern, mask);
	return match_text(narrow, pattern, sensitive);
}

static WCHAR path_letter(WCHAR letter) { return letter == '/' ? '\\' : (WCHAR)(ULONG_PTR)CharUpperW((WCHAR *)(ULONG_PTR)letter); }

/* Whether a path ends as another does; where the two stop being the same is told. */
API(BOOL) SymMatchFileNameW(PCWSTR name, PCWSTR match, PWSTR *name_stop, PWSTR *match_stop)
{
	const WCHAR *left = name + lstrlenW(name) - 1, *right = match + lstrlenW(match) - 1;
	while (left >= name && right >= match && path_letter(*left) == path_letter(*right)) {
		--left;
		--right;
	}
	if (name_stop)
		*name_stop = (WCHAR *)left;
	if (match_stop)
		*match_stop = (WCHAR *)right;
	return right < match;
}

API(BOOL) SymMatchFileName(PCSTR name, PCSTR match, PSTR *name_stop, PSTR *match_stop)
{
	const char *left = name + length_of(name) - 1, *right = match + length_of(match) - 1;
	while (left >= name && right >= match && path_letter((BYTE)*left) == path_letter((BYTE)*right)) {
		--left;
		--right;
	}
	if (name_stop)
		*name_stop = (char *)left;
	if (match_stop)
		*match_stop = (char *)right;
	return right < match;
}

static size_t readable(const char *name, char *out, size_t size, DWORD flags)
{
	void *room = *name == '?' || (flags & UNDECORATE_TYPE_ONLY) ? HeapAlloc(GetProcessHeap(), 0, UNDECORATE_ROOM) : NULL;
	size_t length = room ? undecorate(name, out, size, flags, room) : 0;
	release(room);
	if (!length) {
		length = copy_text(out, size, name);
		if (length >= size)
			length = size - 1;
	}
	return length;
}

API(DWORD) UnDecorateSymbolName(PCSTR name, PSTR out, DWORD size, DWORD flags)
{
	if (!name || !out || !size) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return 0;
	}
	return (DWORD)readable(name, out, size, flags);
}

API(DWORD) UnDecorateSymbolNameW(PCWSTR name, PWSTR out, DWORD size, DWORD flags)
{
	DWORD length = 0;
	if (!name || !out || !size) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return 0;
	}
	char *narrow = grab(8192 + 8192);
	if (narrow) {
		to_ansi(narrow, 8192, name);
		readable(narrow, narrow + 8192, 8192, flags);
		to_wide(out, (int)size, narrow + 8192);
		length = (DWORD)lstrlenW(out);
		release(narrow);
	}
	return length;
}

/* The name a symbol is shown with: names of the linker and exported ones lose what the compiler added. */
static const char *shown(const symbol *one, char *room, size_t size)
{
	if (!(symbol_options & SYMOPT_UNDNAME) || one->tag != TAG_PUBLIC)
		return one->name;
	if (*one->name == '?') {
		readable(one->name, room, size, UNDECORATE_NAME_ONLY);
		return room;
	}
	return one->name + one->lead;
}

typedef struct found {
	module *in;
	const symbol *one;
} found;

static BOOL wanted_kind(const symbol *one)
{
	return !(one->tag == TAG_PUBLIC ? symbol_options & SYMOPT_NO_PUBLICS : symbol_options & SYMOPT_PUBLICS_ONLY);
}
