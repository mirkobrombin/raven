#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* Locale information, whether the runtime or the program answers it: lengths, texts, numbers and the failures. */

static int same(const WCHAR *left, const WCHAR *right)
{
	while (*left && *left == *right)
		++left, ++right;
	return *left == *right;
}

/* How many locales the routine heard of, those with a region and those of a language alone, and whether Italian was among them. */
static unsigned regions, languages;
static BOOL italian;
static BOOL CALLBACK locale_found(LPWSTR name, DWORD flags, LPARAM parameter)
{
	if (parameter != (LPARAM)&regions || !(flags & LOCALE_WINDOWS))
		regions = 100000;
	if (flags & LOCALE_SPECIFICDATA)
		++regions;
	if (flags & LOCALE_NEUTRALDATA)
		++languages;
	if (same(name, L"it-IT") && flags & LOCALE_SPECIFICDATA)
		italian = TRUE;
	return TRUE;
}

static BOOL CALLBACK locale_first(LPWSTR name, DWORD flags, LPARAM parameter)
{
	++*(unsigned *)parameter;
	return FALSE;
}

/* What locales other than the user's say, by name and by number, and dates and numbers written their way. */
static int other_locales(void)
{
	static const struct {
		const WCHAR *name;
		LCID number;
		LCTYPE type;
		const WCHAR *text;
	} fields[] = {
		{L"it-IT", 0x410, LOCALE_SNATIVELANGNAME, L"italiano"}, {L"it-IT", 0x410, LOCALE_SDECIMAL, L","}, {L"it-IT", 0x410, LOCALE_SSHORTDATE, L"dd/MM/yyyy"},
		{L"it-IT", 0x410, LOCALE_SMONTHNAME1, L"gennaio"}, {L"it-IT", 0x410, LOCALE_SENGLISHDISPLAYNAME, L"Italian (Italy)"}, {L"it-IT", 0x410, LOCALE_ILANGUAGE, L"0410"},
		{L"it-IT", 0x410, LOCALE_SINTLSYMBOL, L"EUR"}, {L"it-IT", 0x410, LOCALE_ITIME, L"1"}, {L"it-IT", 0x410, LOCALE_IDATE, L"1"},
		{L"de-DE", 0x407, LOCALE_SSHORTDATE, L"dd.MM.yyyy"}, {L"de-DE", 0x407, LOCALE_SDAYNAME1, L"Montag"}, {L"de-DE", 0x407, LOCALE_SABBREVLANGNAME, L"DEU"},
		{L"ja-JP", 0x411, LOCALE_SDAYNAME1, L"\x6708\x66dc\x65e5"}, {L"ja-JP", 0x411, LOCALE_IDEFAULTANSICODEPAGE, L"932"}, {L"ja-JP", 0x411, LOCALE_IDATE, L"2"},
		{L"ru-RU", 0x419, LOCALE_IDEFAULTCODEPAGE, L"866"}, {L"ru-RU", 0x419, LOCALE_SPARENT, L"ru"}, {L"zh-CN", 0x804, LOCALE_SPARENT, L"zh-Hans"},
		{L"ar-SA", 0x401, LOCALE_IREADINGLAYOUT, L"1"}, {L"en-GB", 0x809, LOCALE_SCURRENCY, L"\xa3"}, {L"en-GB", 0x809, LOCALE_IMEASURE, L"0"},
		{L"fr", 0xc, LOCALE_SNAME, L"fr"}, {L"fr", 0xc, LOCALE_INEUTRAL, L"1"}, {L"fr", 0xc, LOCALE_SMONTHNAME2, L"f\xe9vrier"},
		{L"", LOCALE_INVARIANT, LOCALE_SENGLANGUAGE, L"Invariant Language"}, {L"", LOCALE_INVARIANT, LOCALE_SSHORTDATE, L"MM/dd/yyyy"},
	};
	const SYSTEMTIME day = {2026, 5, 0, 7, 21, 5, 9, 0};
	WCHAR text[96];
	char narrow[96];
	DWORD number = 0;
	for (unsigned index = 0; index < ARRAYSIZE(fields); ++index) {
		if (!GetLocaleInfoEx(fields[index].name, fields[index].type, text, ARRAYSIZE(text)) || !same(text, fields[index].text))
			return 100 + (int)index;
		if (!GetLocaleInfoW(fields[index].number, fields[index].type, text, ARRAYSIZE(text)) || !same(text, fields[index].text))
			return 130 + (int)index;
	}
	if (GetLocaleInfoW(0x410, LOCALE_ILANGUAGE | LOCALE_RETURN_NUMBER, (LPWSTR)&number, 2) != 2 || number != 0x410)
		return 160;
	SetLastError(0);
	if (GetLocaleInfoW(0x410, LOCALE_SDECIMAL | LOCALE_RETURN_NUMBER, (LPWSTR)&number, 2) || GetLastError() != ERROR_INVALID_FLAGS)
		return 161;
	SetLastError(0);
	if (GetLocaleInfoEx(L"xx-YY", LOCALE_SDECIMAL, text, 64) || GetLastError() != ERROR_INVALID_PARAMETER)
		return 162;
	/* The narrow form writes in the code page of the locale asked about. */
	if (GetLocaleInfoA(0x419, LOCALE_SABBREVMONTHNAME5, narrow, sizeof narrow) != 4 || (BYTE)narrow[0] != 0xec || (BYTE)narrow[1] != 0xe0 || (BYTE)narrow[2] != 0xe9)
		return 163;
	/* A month beside its day is in another case; the day of the week is found out. */
	if (!GetDateFormatEx(L"ru-RU", 0, &day, L"dddd, d MMMM", text, ARRAYSIZE(text), NULL) ||
		!same(text, L"\x447\x435\x442\x432\x435\x440\x433, 7 \x43c\x430\x44f") ||
		!GetDateFormatEx(L"ru-RU", DATE_LONGDATE, &day, NULL, text, ARRAYSIZE(text), NULL) || !same(text, L"7 \x43c\x430\x44f 2026 \x433."))
		return 164;
	if (!GetDateFormatW(0x415, 0, &day, L"MMMM", text, ARRAYSIZE(text)) || !same(text, L"maj") || !GetDateFormatW(0x415, 0, &day, L"d MMMM", text, ARRAYSIZE(text)) ||
		!same(text, L"7 maja"))
		return 165;
	if (!GetDateFormatW(0x410, DATE_SHORTDATE, &day, NULL, text, ARRAYSIZE(text)) || !same(text, L"07/05/2026"))
		return 166;
	if (!GetTimeFormatW(0x410, 0, &day, NULL, text, ARRAYSIZE(text)) || !same(text, L"21:05:09") ||
		!GetTimeFormatW(0x409, TIME_NOSECONDS, &day, NULL, text, ARRAYSIZE(text)) || !same(text, L"9:05 PM") ||
		!GetTimeFormatW(0x409, TIME_NOTIMEMARKER, &day, NULL, text, ARRAYSIZE(text)) || !same(text, L"9:05:09") ||
		!GetTimeFormatW(0x409, TIME_NOMINUTESORSECONDS, &day, NULL, text, ARRAYSIZE(text)) || !same(text, L"9 PM"))
		return 167;
	/* Thailand counts the years of the Buddha. */
	if (!GetDateFormatW(0x41e, DATE_SHORTDATE, &day, NULL, text, ARRAYSIZE(text)) || !same(text, L"7/5/2569"))
		return 168;
	if (!GetNumberFormatW(0x407, 0, L"-1234567.891", NULL, text, ARRAYSIZE(text)) || !same(text, L"-1.234.567,89") ||
		!GetNumberFormatEx(L"hi-IN", 0, L"1234567.891", NULL, text, ARRAYSIZE(text)) || !same(text, L"12,34,567.89"))
		return 169;
	if (!GetCurrencyFormatW(0x410, 0, L"-1234.5", NULL, text, ARRAYSIZE(text)) || !same(text, L"-1.234,50 \x20ac") ||
		!GetCurrencyFormatW(0x411, 0, L"1234.5", NULL, text, ARRAYSIZE(text)) || !same(text, L"\xa5" L"1,235"))
		return 170;
	if (!GetCalendarInfoW(0x40c, CAL_GREGORIAN, CAL_SDAYNAME7, text, ARRAYSIZE(text), NULL) || !same(text, L"dimanche"))
		return 171;
	if (LocaleNameToLCID(L"it", 0) != 0x410 || LocaleNameToLCID(L"it", LOCALE_ALLOW_NEUTRAL_NAMES) != 0x10 || ConvertDefaultLocale(0x7) != 0x407)
		return 172;
	if (ResolveLocaleName(L"it-XX", text, ARRAYSIZE(text)) != 6 || !same(text, L"it-IT") || ResolveLocaleName(L"qqq", text, ARRAYSIZE(text)) != 1)
		return 173;
	if (!IsValidLocale(0x410, LCID_INSTALLED) || IsValidLocale(0x1234, LCID_INSTALLED) || VerLanguageNameW(0x40c, text, ARRAYSIZE(text)) != 15 ||
		!same(text, L"French (France)"))
		return 174;
	/* The thread has a locale of its own. */
	const LCID before = GetThreadLocale();
	if (before != GetUserDefaultLCID() || !SetThreadLocale(0x410) || GetThreadLocale() != 0x410 || SetThreadLocale(0x1234) || !SetThreadLocale(before))
		return 175;
	if (SetThreadUILanguage(0x40c) != 0x40c || GetThreadUILanguage() != 0x40c || SetThreadUILanguage(0) != GetUserDefaultUILanguage())
		return 176;
	/* What the user changes shows at once, but not to who asks for the locale as it is. */
	if (!SetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_SDECIMAL, L"~") || !GetLocaleInfoEx(NULL, LOCALE_SDECIMAL, text, 64) || !same(text, L"~") ||
		!GetNumberFormatW(LOCALE_USER_DEFAULT, 0, L"1.5", NULL, text, 64) || !same(text, L"1~50") ||
		!GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_SDECIMAL | LOCALE_NOUSEROVERRIDE, text, 64) || !same(text, L".") ||
		!SetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_SDECIMAL, L"."))
		return 177;
	return 0;
}

int raven_entry(void)
{
	WCHAR text[64];
	for (int round = 0; round < 3; ++round) {
		if (GetLocaleInfoEx(NULL, LOCALE_SDECIMAL, NULL, 0) != 2 || GetLocaleInfoEx(L"en-US", LOCALE_SDECIMAL, text, 64) != 2 || !same(text, L"."))
			return 1;
		if (GetLocaleInfoEx(NULL, LOCALE_SMONTHNAME1, text, 64) != 8 || !same(text, L"January"))
			return 2;
		if (GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_SSHORTDATE, text, 64) != 9 || !same(text, L"M/d/yyyy"))
			return 3;
		if (GetLocaleInfoEx(NULL, LOCALE_STIMEFORMAT, text, 64) != 11 || !same(text, L"h:mm:ss tt"))
			return 4;
		DWORD number = 0;
		if (GetLocaleInfoEx(NULL, LOCALE_IFIRSTDAYOFWEEK | LOCALE_RETURN_NUMBER, (LPWSTR)&number, 2) != 2 || number != 6)
			return 5;
		if (GetLocaleInfoEx(NULL, LOCALE_SGROUPING | LOCALE_NOUSEROVERRIDE, text, 64) != 4 || !same(text, L"3;0"))
			return 6;
		SetLastError(0);
		if (GetLocaleInfoEx(NULL, LOCALE_SMONTHNAME1, text, 3) || GetLastError() != ERROR_INSUFFICIENT_BUFFER)
			return 7;
		SetLastError(0);
		if (GetLocaleInfoEx(NULL, 0x7d, text, 64) || GetLastError() != ERROR_INVALID_PARAMETER)
			return 8;
		/* The text ends at its terminator and leaves the rest of the buffer alone. */
		text[5] = 0x1234;
		if (GetLocaleInfoEx(NULL, LOCALE_SCURRENCY, text, 64) != 2 || !same(text, L"$") || text[5] != 0x1234)
			return 9;
	}
	unsigned first = 0;
	if (!EnumSystemLocalesEx(locale_found, LOCALE_ALL, (LPARAM)&regions, NULL) || regions < 200 || regions > 1000 || languages < 70 || !italian)
		return 10;
	const unsigned all = regions, alone = languages;
	regions = languages = 0;
	if (!EnumSystemLocalesEx(locale_found, LOCALE_WINDOWS | LOCALE_SPECIFICDATA, (LPARAM)&regions, NULL) || regions != all || languages)
		return 11;
	if (!EnumSystemLocalesEx(locale_found, LOCALE_SUPPLEMENTAL, (LPARAM)&regions, NULL) || regions != all || languages)
		return 12;
	if (!EnumSystemLocalesEx(locale_found, LOCALE_NEUTRALDATA, (LPARAM)&regions, NULL) || regions != all || languages != alone)
		return 13;
	if (!EnumSystemLocalesEx(locale_first, LOCALE_ALL, (LPARAM)&first, NULL) || first != 1)
		return 40;
	SetLastError(0);
	if (EnumSystemLocalesEx(NULL, 0, 0, NULL) || GetLastError() != ERROR_INVALID_PARAMETER)
		return 14;
	SetLastError(0);
	if (EnumSystemLocalesEx(locale_found, 0, 0, &first) || GetLastError() != ERROR_INVALID_PARAMETER)
		return 15;
	SetLastError(0);
	if (EnumSystemLocalesEx(locale_found, 0x80000000, 0, NULL) || GetLastError() != ERROR_INVALID_FLAGS)
		return 16;
	if (!IsValidLocaleName(L"en-US") || !IsValidLocaleName(L"EN-us") || IsValidLocaleName(L"invalid-locale") || IsValidLocaleName(L"en-US-extra"))
		return 17;
	/* Names convert to identifiers and back; the culture-neutral "x-none" is no locale. */
	WCHAR name[LOCALE_NAME_MAX_LENGTH];
	if (LocaleNameToLCID(L"it-IT", 0) != 0x410 || LocaleNameToLCID(L"EN-us", 0) != 0x409 || LocaleNameToLCID(L"", 0) != 0x7f) return 18;
	SetLastError(0);
	if (LocaleNameToLCID(L"x-none", 0) || GetLastError() != ERROR_INVALID_PARAMETER) return 19;
	if (LCIDToLocaleName(0x407, name, LOCALE_NAME_MAX_LENGTH, 0) != 6 || name[0] != 'd' || name[3] != 'D') return 20;
	if (LCIDToLocaleName(0x1234, name, LOCALE_NAME_MAX_LENGTH, 0)) return 21;
	if (LCIDToLocaleName(0x459, name, LOCALE_NAME_MAX_LENGTH, 0) != 11 || lstrcmpW(name, L"sd-Deva-IN")) return 22;
	if (LocaleNameToLCID(L"ar-EG", 0) != 0xc01) return 23;
	/* The fields of numbers, money and dates with the values Windows gives for en-US. */
	static const struct {
		LCTYPE type;
		const WCHAR *text;
	} fields[] = {
		{LOCALE_IDIGITS, L"2"}, {LOCALE_ILZERO, L"1"}, {LOCALE_SNATIVEDIGITS, L"0123456789"}, {LOCALE_SMONDECIMALSEP, L"."},
		{LOCALE_SMONTHOUSANDSEP, L","}, {LOCALE_SMONGROUPING, L"3;0"}, {LOCALE_ICURRDIGITS, L"2"}, {LOCALE_ILDATE, L"0"},
		{LOCALE_ICENTURY, L"1"}, {LOCALE_IDAYLZERO, L"0"}, {LOCALE_IMONLZERO, L"0"}, {LOCALE_ITIMEMARKPOSN, L"0"},
		{LOCALE_SYEARMONTH, L"MMMM yyyy"}, {LOCALE_SENGCURRNAME, L"US Dollar"}, {LOCALE_SNATIVECURRNAME, L"US Dollar"},
	};
	for (unsigned index = 0; index < sizeof fields / sizeof *fields; ++index)
		if (!GetLocaleInfoEx(L"en-US", fields[index].type, text, 64) || !same(text, fields[index].text))
			return 24;
	return other_locales();
}
