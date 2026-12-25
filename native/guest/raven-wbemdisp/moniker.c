/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wbemdisp component: names such as winmgmts:{impersonationLevel=impersonate,(Debug)}!\\.\root\cimv2:Win32_Process, which stand for a
 * connection or an object. */
#include "wbemdisp.h"

static BOOL same(const WCHAR *text, int length, const WCHAR *word) { return lstrlenW(word) == length && !StrCmpNIW(text, word, length); }

static const WCHAR *const impersonations[] = {NULL, L"anonymous", L"identify", L"impersonate", L"delegate"};
static const WCHAR *const authentications[] = {L"default", L"none", L"connect", L"call", L"pkt", L"pktIntegrity", L"pktPrivacy"};

static int find_word(const WCHAR *const *words, int count, const WCHAR *text, int length)
{
	int index;
	for (index = 0; index < count; ++index)
		if (words[index] && same(text, length, words[index]))
			return index;
	return -1;
}

static const WCHAR *skip_spaces(const WCHAR *at)
{
	while (*at == ' ')
		++at;
	return at;
}

/* A list of privileges such as (Debug, !Shutdown). */
static const WCHAR *read_privileges(const WCHAR *at, ISWbemSecurity *security)
{
	ISWbemPrivilegeSet *set = NULL;
	ISWbemSecurity_get_Privileges(security, &set);
	while (at && *at && *at != ')') {
		const WCHAR *word = at = skip_spaces(at + 1);
		VARIANT_BOOL on = VARIANT_TRUE;
		WCHAR name[80];
		int length;
		ISWbemPrivilege *one = NULL;
		BSTR text;
		if (*word == '!') {
			on = VARIANT_FALSE;
			word = skip_spaces(word + 1);
		}
		for (at = word; *at && *at != ',' && *at != ')' && *at != ' '; ++at)
			;
		length = (int)(at - word);
		at = skip_spaces(at);
		if (!length || length > 40 || (*at != ',' && *at != ')')) {
			at = NULL;
			break;
		}
		lstrcpyW(name, L"Se");
		lstrcpynW(name + 2, word, length + 1);
		lstrcatW(name, L"Privilege");
		text = SysAllocString(name);
		if (!set || FAILED(ISWbemPrivilegeSet_AddAsString(set, text, on, &one)))
			at = NULL;
		SysFreeString(text);
		if (one)
			ISWbemPrivilege_Release(one);
	}
	if (set)
		ISWbemPrivilegeSet_Release(set);
	return at && *at ? at + 1 : NULL;
}

/* What braces and brackets say before the place; tells where the place begins, or NULL for what cannot be read. */
static const WCHAR *read_settings(const WCHAR *at, ISWbemSecurity *security)
{
	at = skip_spaces(at);
	if (*at == '{') {
		do {
			const WCHAR *word = at = skip_spaces(at + 1), *value;
			int length, found;
			if (*at == '(') {
				if (!(at = read_privileges(at, security)))
					return NULL;
				at = skip_spaces(at);
				continue;
			}
			for (; *at && *at != '=' && *at != '}' && *at != ','; ++at)
				;
			if (*at != '=')
				return NULL;
			for (length = (int)(at - word); length && word[length - 1] == ' '; --length)
				;
			value = at = skip_spaces(at + 1);
			for (; *at && *at != '}' && *at != ',' && *at != ' '; ++at)
				;
			if (same(word, length, L"impersonationLevel")) {
				if ((found = find_word(impersonations, ARRAYSIZE(impersonations), value, (int)(at - value))) < 0)
					return NULL;
				ISWbemSecurity_put_ImpersonationLevel(security, (WbemImpersonationLevelEnum)found);
			} else if (same(word, length, L"authenticationLevel")) {
				if ((found = find_word(authentications, ARRAYSIZE(authentications), value, (int)(at - value))) < 0)
					return NULL;
				ISWbemSecurity_put_AuthenticationLevel(security, (WbemAuthenticationLevelEnum)found);
			} else if (!same(word, length, L"authority")) {
				return NULL;
			}
			at = skip_spaces(at);
		} while (*at == ',');
		if (*at != '}')
			return NULL;
		at = skip_spaces(at + 1);
	}
	if (*at == '[') {
		if (!(at = StrChrW(at, ']')))
			return NULL;
		at = skip_spaces(at + 1);
	}
	return *at == '!' ? at + 1 : at;
}

/* Whether a path without a colon is of namespaces: those are written with slashes, or are the root. */
static BOOL is_namespace(const WCHAR *path)
{
	const WCHAR *at;
	if (*path == '\\' || *path == '/')
		return TRUE;
	for (at = path; *at && *at != '=' && *at != '"'; ++at)
		if (*at == '\\' || *at == '/')
			return TRUE;
	return !*at && !lstrcmpiW(path, L"root");
}
