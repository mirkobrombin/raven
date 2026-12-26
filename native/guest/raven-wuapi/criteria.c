/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wuapi component: what a search may ask for. Conditions are joined by "and", groups of them by "or", which no group has inside, and
 * parentheses may stand around either. */
#include "wuapi.h"

typedef struct {
	const WCHAR *at;
	/* An "or" was met, and the conditions seen so far in the group being read. */
	BOOL either, named;
} reader;

typedef enum { TAKES_FLAG, TAKES_NUMBER, TAKES_ID, TAKES_CATEGORY, TAKES_TYPE, TAKES_ACTION } value_kind;

static const struct {
	const WCHAR *name;
	value_kind takes;
} conditions[] = {{L"IsInstalled", TAKES_FLAG}, {L"IsHidden", TAKES_FLAG}, {L"IsAssigned", TAKES_FLAG}, {L"BrowseOnly", TAKES_FLAG},
	{L"AutoSelectOnWebSites", TAKES_FLAG}, {L"IsPresent", TAKES_FLAG}, {L"RebootRequired", TAKES_FLAG}, {L"RevisionNumber", TAKES_NUMBER},
	{L"UpdateID", TAKES_ID}, {L"CategoryIDs", TAKES_CATEGORY}, {L"Type", TAKES_TYPE}, {L"DeploymentAction", TAKES_ACTION}};

static BOOL is_letter(WCHAR c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

static void skip_blanks(reader *in)
{
	while (*in->at == ' ' || *in->at == '\t' || *in->at == '\r' || *in->at == '\n')
		++in->at;
}

static BOOL take_sign(reader *in, const WCHAR *sign)
{
	const int length = lstrlenW(sign);
	skip_blanks(in);
	if (StrCmpNW(in->at, sign, length))
		return FALSE;
	in->at += length;
	return TRUE;
}

static BOOL take_word(reader *in, const WCHAR *word)
{
	const int length = lstrlenW(word);
	skip_blanks(in);
	if (StrCmpNIW(in->at, word, length) || is_letter(in->at[length]))
		return FALSE;
	in->at += length;
	return TRUE;
}

static BOOL take_number(reader *in, DWORD *out)
{
	skip_blanks(in);
	if (*in->at < '0' || *in->at > '9')
		return FALSE;
	for (*out = 0; *in->at >= '0' && *in->at <= '9'; ++in->at)
		*out = *out * 10 + (*in->at - '0');
	return TRUE;
}

static BOOL take_text(reader *in, WCHAR *out, int room)
{
	int length = 0;
	if (!take_sign(in, L"'"))
		return FALSE;
	while (*in->at && *in->at != '\'' && length < room - 1)
		out[length++] = *in->at++;
	out[length] = 0;
	return *in->at == '\'' && ++in->at;
}

static BOOL is_id(const WCHAR *text)
{
	WCHAR read[37];
	const BSTR copy = SysAllocString(text);
	const HRESULT status = read_service(copy, read);
	SysFreeString(copy);
	return SUCCEEDED(status);
}
