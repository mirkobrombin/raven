// An import the library it names forwards to a library this program does not import: Microsoft.Internal.FrameworkUdk.dll forwards
// Mui_GetFontFallbackLanguageList to bcp47langs.dll, which the loader brings in to resolve it, as Windows does. The exit code names the
// first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

__declspec(dllimport) HRESULT WINAPI Mui_GetFontFallbackLanguageList(const WCHAR *locale, SIZE_T capacity, WCHAR *list, SIZE_T *required);

int raven_entry(void)
{
	WCHAR list[LOCALE_NAME_MAX_LENGTH];
	SIZE_T required = 0;
	if (FAILED(Mui_GetFontFallbackLanguageList(L"en-US", ARRAYSIZE(list), list, &required)) || !required)
		return 1;
	if (!GetModuleHandleW(L"bcp47langs.dll"))
		return 2;
	return 0;
}
