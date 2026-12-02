// A region as Windows describes it: GetGeoInfoEx by two-letter code and by number, and the codes it does not know. The exit code
// names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

typedef int (WINAPI *geo_info_ex)(const WCHAR *, DWORD, WCHAR *, int);

static BOOL geo_is(geo_info_ex info, const WCHAR *name, DWORD type, const WCHAR *expected)
{
	WCHAR text[64];
	const int length = info(name, type, text, ARRAYSIZE(text));
	return length == lstrlenW(expected) + 1 && info(name, type, NULL, 0) == length && !lstrcmpW(text, expected);
}

int raven_entry(void)
{
	geo_info_ex info = (geo_info_ex)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetGeoInfoEx");
	if (!info)
		return 1;
	// GEO_ISO2, GEO_ISO3, GEO_FRIENDLYNAME, GEO_ISO_UN_NUMBER, GEO_CURRENCYCODE, GEO_NAME.
	if (!geo_is(info, L"US", 5, L"USA") || !geo_is(info, L"US", 12, L"840") || !geo_is(info, L"US", 15, L"USD") ||
		!geo_is(info, L"US", 8, L"United States") || !geo_is(info, L"840", 4, L"US") || !geo_is(info, L"us", 17, L"US"))
		return 2;
	WCHAR none[8];
	SetLastError(0);
	if (info(L"ZZ", 4, none, ARRAYSIZE(none)) || GetLastError() != ERROR_INVALID_PARAMETER)
		return 3;
	return 0;
}
