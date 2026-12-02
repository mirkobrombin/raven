// Whether a language tag is well formed by the syntax of BCP 47 (RFC 5646), as the resource loader of the Windows App SDK asks before
// it takes a language: language, script, region, variants, extensions and a private use part, private use alone, and the
// grandfathered tags. The exit code names the first tag answered wrongly.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static const WCHAR *const good[] = {L"en", L"en-US", L"zh-Hant-TW", L"sr-Latn-RS", L"es-419", L"de-CH-1901", L"sl-rozaj-biske",
	L"en-a-bbb-x-a-ccc", L"x-private", L"qaa-Qaaa-QM-x-southern", L"i-klingon", L"zh-min-nan", L"EN-us", L"english", L"zh-yue-HK"};
static const WCHAR *const bad[] = {L"", L"e", L"en_US", L"en-", L"-en", L"en--US", L"abcdefghi", L"en-US-a", L"en-x", L"de-419-DE",
	L"en-US-x-abcdefghi", L"1en", L"en-a"};

int raven_entry(void)
{
	HMODULE library = LoadLibraryW(L"bcp47mrm.dll");
	if (!library)
		return 1;
	BOOLEAN (WINAPI *well_formed)(const WCHAR *) = (void *)GetProcAddress(library, "IsWellFormedTag");
	if (!well_formed)
		return 2;
	for (UINT index = 0; index < ARRAYSIZE(good); ++index)
		if (!well_formed(good[index]))
			return 10 + index;
	for (UINT index = 0; index < ARRAYSIZE(bad); ++index)
		if (well_formed(bad[index]))
			return 40 + index;
	return well_formed(NULL) ? 3 : 0;
}
