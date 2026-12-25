#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* A program under a system set to another language than US English: the user's formats, the code pages of the narrow functions and the
   registry follow it. Returns 0, or the number of the check that failed. */

static int same(const WCHAR *left, const WCHAR *right)
{
	while (*left && *left == *right)
		++left, ++right;
	return *left == *right;
}

struct place {
	LCID number;
	const WCHAR *name, *decimal, *date, *month;
	UINT ansi, oem;
	GEOID region;
	/* One letter of the language in its ANSI page. */
	WCHAR letter;
	const char *bytes;
};

static const struct place places[] = {
	{0x410, L"it-IT", L",", L"dd/MM/yyyy", L"gennaio", 1252, 850, 118, 0xe8, "\xe8"},
	{0x411, L"ja-JP", L".", L"yyyy/MM/dd", L"1\x6708", 932, 932, 122, 0x3042, "\x82\xa0"},
	{0x419, L"ru-RU", L",", L"dd.MM.yyyy", L"\x44f\x43d\x432\x430\x440\x44c", 1251, 866, 203, 0x416, "\xc6"},
};

int raven_entry(void)
{
	const LCID user = GetUserDefaultLCID();
	const struct place *place = places;
	WCHAR text[96];
	char narrow[16];
	while (place != places + ARRAYSIZE(places) && place->number != user)
		++place;
	if (place == places + ARRAYSIZE(places))
		return 1;
	if (GetSystemDefaultLCID() != user || GetThreadLocale() != user || GetUserDefaultUILanguage() != user || GetThreadUILanguage() != user)
		return 2;
	if (GetACP() != place->ansi || GetOEMCP() != place->oem || GetUserGeoID(GEOCLASS_NATION) != place->region)
		return 3;
	if (!GetUserDefaultLocaleName(text, ARRAYSIZE(text)) || !same(text, place->name) || LocaleNameToLCID(NULL, 0) != user)
		return 4;
	for (int form = 0; form < 3; ++form) {
		const LCID number = form == 0 ? LOCALE_USER_DEFAULT : form == 1 ? user : 0;
		if (!GetLocaleInfoW(number, LOCALE_SDECIMAL, text, ARRAYSIZE(text)) || !same(text, place->decimal) ||
			!GetLocaleInfoW(number, LOCALE_SSHORTDATE, text, ARRAYSIZE(text)) || !same(text, place->date))
			return 5;
		if (!GetLocaleInfoEx(form ? place->name : NULL, LOCALE_SMONTHNAME1, text, ARRAYSIZE(text)) || !same(text, place->month))
			return 6;
	}
	/* US English is there still, though it is not the user's. */
	if (!GetLocaleInfoEx(L"en-US", LOCALE_SMONTHNAME1, text, ARRAYSIZE(text)) || !same(text, L"January") ||
		!GetLocaleInfoW(0x409, LOCALE_SSHORTDATE, text, ARRAYSIZE(text)) || !same(text, L"M/d/yyyy") || LocaleNameToLCID(L"en-US", 0) != 0x409)
		return 7;
	const int length = WideCharToMultiByte(CP_ACP, 0, &place->letter, 1, narrow, sizeof narrow, NULL, NULL);
	if (length != lstrlenA(place->bytes))
		return 8;
	narrow[length] = 0;
	if (lstrcmpA(narrow, place->bytes) || MultiByteToWideChar(CP_ACP, 0, narrow, -1, text, ARRAYSIZE(text)) != 2 || text[0] != place->letter)
		return 9;
	/* The narrow functions of files, variables and the registry use the same page. */
	WCHAR value[8] = {place->letter, 0};
	if (!SetEnvironmentVariableW(L"RAVEN_LETTER", value) || GetEnvironmentVariableA("RAVEN_LETTER", narrow, sizeof narrow) != (DWORD)length || lstrcmpA(narrow, place->bytes))
		return 10;
	DWORD size = sizeof text;
	if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\International", L"LocaleName", RRF_RT_REG_SZ, NULL, text, &size) || !same(text, place->name))
		return 11;
	size = sizeof text;
	if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\International", L"sShortDate", RRF_RT_REG_SZ, NULL, text, &size) || !same(text, place->date))
		return 12;
	return 0;
}
