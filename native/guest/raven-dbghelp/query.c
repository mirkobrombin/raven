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
