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

static BOOL read_condition(reader *in)
{
	WCHAR text[64];
	DWORD number;
	int index;
	for (index = 0; index < (int)ARRAYSIZE(conditions) && !take_word(in, conditions[index].name); ++index) {}
	if (index == (int)ARRAYSIZE(conditions))
		return FALSE;
	switch (conditions[index].takes) {
	case TAKES_FLAG: return take_sign(in, L"=") && take_number(in, &number) && number <= 1;
	case TAKES_NUMBER: return take_sign(in, L"=") && take_number(in, &number);
	case TAKES_CATEGORY: return take_word(in, L"contains") && take_text(in, text, ARRAYSIZE(text)) && is_id(text);
	case TAKES_ID:
		/* A group names one update. */
		if (in->named)
			return FALSE;
		in->named = TRUE;
		return (take_sign(in, L"!=") || take_sign(in, L"=")) && take_text(in, text, ARRAYSIZE(text)) && is_id(text);
	case TAKES_TYPE:
		return (take_sign(in, L"!=") || take_sign(in, L"=")) && take_text(in, text, ARRAYSIZE(text)) &&
			(!lstrcmpiW(text, L"Software") || !lstrcmpiW(text, L"Driver"));
	case TAKES_ACTION:
		return take_sign(in, L"=") && (take_sign(in, L"*") || (take_text(in, text, ARRAYSIZE(text)) &&
			(!lstrcmpiW(text, L"Installation") || !lstrcmpiW(text, L"Uninstallation"))));
	}
	return FALSE;
}

/* Conditions joined by "and" and "or"; inside a group that others are joined to there is no "or". */
static BOOL read_groups(reader *in, int depth)
{
	BOOL either = FALSE, joined = FALSE;
	for (;;) {
		if (take_sign(in, L"(")) {
			in->either = FALSE;
			if (depth > 32 || !read_groups(in, depth + 1) || !take_sign(in, L")"))
				return FALSE;
			either |= in->either;
		} else if (!read_condition(in)) {
			return FALSE;
		}
		if (joined && either)
			return FALSE;
		if (take_word(in, L"and")) {
			joined = TRUE;
			if (either)
				return FALSE;
		} else if (take_word(in, L"or")) {
			in->named = FALSE;
			if (!read_groups(in, depth))
				return FALSE;
			in->either = TRUE;
			return TRUE;
		} else {
			in->either = either;
			return TRUE;
		}
	}
}

BOOL criteria_read(const WCHAR *text)
{
	reader in = {text};
	skip_blanks(&in);
	if (!*in.at)
		return TRUE;
	if (!read_groups(&in, 0))
		return FALSE;
	skip_blanks(&in);
	return !*in.at;
}
