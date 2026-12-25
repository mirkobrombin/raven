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
