/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: kernel32's language groups, the sets of locales Windows once installed apart. */
#include "ntdll_private.h"

static const struct {
	LGRPID group;
	const WCHAR *name;
	/* Some locales of the group, as Windows lists them first. */
	LCID locales[8];
} groups[] = {
	{LGRPID_WESTERN_EUROPE, L"Western Europe and United States", {0x0409, 0x0809, 0x0407, 0x040c, 0x0410, 0x0c0a, 0x0413, 0x0416}},
	{LGRPID_CENTRAL_EUROPE, L"Central Europe", {0x0405, 0x040e, 0x0415, 0x0418, 0x041a, 0x041b, 0x041c, 0x0424}},
	{LGRPID_BALTIC, L"Baltic", {0x0425, 0x0426, 0x0427}},
	{LGRPID_GREEK, L"Greek", {0x0408}},
	{LGRPID_CYRILLIC, L"Cyrillic", {0x0402, 0x0419, 0x0422, 0x0423, 0x042f, 0x043f, 0x0444, 0x0450}},
	{LGRPID_TURKIC, L"Turkic", {0x041f, 0x042c, 0x0443}},
	{LGRPID_JAPANESE, L"Japanese", {0x0411}},
	{LGRPID_KOREAN, L"Korean", {0x0412}},
	{LGRPID_TRADITIONAL_CHINESE, L"Traditional Chinese", {0x0404, 0x0c04, 0x1404}},
	{LGRPID_SIMPLIFIED_CHINESE, L"Simplified Chinese", {0x0804, 0x1004}},
	{LGRPID_THAI, L"Thai", {0x041e}},
	{LGRPID_HEBREW, L"Hebrew", {0x040d}},
	{LGRPID_ARABIC, L"Arabic", {0x0401, 0x0420, 0x0429, 0x0801, 0x0c01, 0x1001, 0x1401, 0x1801}},
	{LGRPID_VIETNAMESE, L"Vietnamese", {0x042a}},
	{LGRPID_INDIC, L"Indic", {0x0439, 0x0446, 0x0447, 0x0449, 0x044a, 0x044b, 0x044e, 0x044f}},
	{LGRPID_GEORGIAN, L"Georgian", {0x0437}},
	{LGRPID_ARMENIAN, L"Armenian", {0x042b}},
};

NATIVE(BOOL) IsValidLanguageGroup(LGRPID group, DWORD flags)
{
	if (flags != LGRPID_INSTALLED && flags != LGRPID_SUPPORTED)
		return FALSE;
	return group >= LGRPID_WESTERN_EUROPE && group <= LGRPID_ARMENIAN;
}

static BOOL is_request(const void *routine, DWORD flags)
{
	if (!routine)
		SetLastError(ERROR_INVALID_PARAMETER);
	else if (flags && flags != LGRPID_INSTALLED && flags != LGRPID_SUPPORTED)
		SetLastError(ERROR_INVALID_FLAGS);
	else
		return TRUE;
	return FALSE;
}

static WCHAR *hexadecimal(LCID value, WCHAR *text)
{
	for (int index = 7; index >= 0; --index, value >>= 4)
		text[index] = L"0123456789abcdef"[value & 15];
	text[8] = 0;
	return text;
}

NATIVE(BOOL) EnumSystemLanguageGroupsW(LANGUAGEGROUP_ENUMPROCW routine, DWORD flags, LONG_PTR value)
{
	if (!is_request(routine, flags))
		return FALSE;
	for (SIZE_T index = 0; index < ARRAYSIZE(groups); ++index) {
		WCHAR number[3] = {(WCHAR)('0' + groups[index].group / 10), (WCHAR)('0' + groups[index].group % 10)}, name[40];
		if (number[0] == '0') {
			number[0] = number[1];
			number[1] = 0;
		}
		lstrcpyW(name, groups[index].name);
		if (!routine(groups[index].group, number, name, flags ? flags : LGRPID_SUPPORTED, value))
			break;
	}
	return TRUE;
}

NATIVE(BOOL) EnumSystemLanguageGroupsA(LANGUAGEGROUP_ENUMPROCA routine, DWORD flags, LONG_PTR value)
{
	if (!is_request(routine, flags))
		return FALSE;
	for (SIZE_T index = 0; index < ARRAYSIZE(groups); ++index) {
		char number[3] = {(char)('0' + groups[index].group / 10), (char)('0' + groups[index].group % 10)}, name[40];
		if (number[0] == '0') {
			number[0] = number[1];
			number[1] = 0;
		}
		WideCharToMultiByte(CP_ACP, 0, groups[index].name, -1, name, sizeof name, NULL, NULL);
		if (!routine(groups[index].group, number, name, flags ? flags : LGRPID_SUPPORTED, value))
			break;
	}
	return TRUE;
}

NATIVE(BOOL) EnumLanguageGroupLocalesW(LANGGROUPLOCALE_ENUMPROCW routine, LGRPID group, DWORD flags, LONG_PTR value)
{
	if (flags || !is_request(routine, flags)) {
		SetLastError(flags ? ERROR_INVALID_FLAGS : ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	for (SIZE_T index = 0; index < ARRAYSIZE(groups); ++index)
		for (SIZE_T at = 0; groups[index].group == group && at < ARRAYSIZE(groups[index].locales) && groups[index].locales[at]; ++at) {
			WCHAR text[9];
			if (!routine(group, groups[index].locales[at], hexadecimal(groups[index].locales[at], text), value))
				return TRUE;
		}
	return TRUE;
}

NATIVE(BOOL) EnumLanguageGroupLocalesA(LANGGROUPLOCALE_ENUMPROCA routine, LGRPID group, DWORD flags, LONG_PTR value)
{
	if (flags || !is_request(routine, flags)) {
		SetLastError(flags ? ERROR_INVALID_FLAGS : ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	for (SIZE_T index = 0; index < ARRAYSIZE(groups); ++index)
		for (SIZE_T at = 0; groups[index].group == group && at < ARRAYSIZE(groups[index].locales) && groups[index].locales[at]; ++at) {
			WCHAR text[9];
			char narrow[9];
			hexadecimal(groups[index].locales[at], text);
			for (SIZE_T digit = 0; digit < 9; ++digit)
				narrow[digit] = (char)text[digit];
			if (!routine(group, groups[index].locales[at], narrow, value))
				return TRUE;
		}
	return TRUE;
}

#define NO_LOCALE 0
#define UNNAMED_LOCALE 0x1000

/* A locale's name, into the room that the counted text has. */
NATIVE(BOOLEAN) RtlLCIDToCultureName(LCID locale, UNICODE_STRING *name)
{
	WCHAR text[LOCALE_NAME_MAX_LENGTH];
	if (locale == NO_LOCALE || locale == UNNAMED_LOCALE || !name || !name->Buffer)
		return FALSE;
	const int count = LCIDToLocaleName(locale, text, ARRAYSIZE(text), LOCALE_ALLOW_NEUTRAL_NAMES);
	if (!count || count * sizeof(WCHAR) > name->MaximumLength)
		return FALSE;
	CopyMemory(name->Buffer, text, count * sizeof(WCHAR));
	name->Length = (USHORT)((count - 1) * sizeof(WCHAR));
	return TRUE;
}

NATIVE(BOOLEAN) RtlCultureNameToLCID(const UNICODE_STRING *name, LCID *locale)
{
	if (!name || !name->Buffer || !name->Length || !locale)
		return FALSE;
	WCHAR *const text = copy_counted(name);
	const LCID found = text ? LocaleNameToLCID(text, LOCALE_ALLOW_NEUTRAL_NAMES) : NO_LOCALE;
	release(text);
	if (found == NO_LOCALE || found == UNNAMED_LOCALE)
		return FALSE;
	*locale = found;
	return TRUE;
}
