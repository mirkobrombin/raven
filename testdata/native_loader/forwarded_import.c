/* A library whose import its library forwards to bcp47langs.dll, which nothing has loaded when the program loads this one. */
#include <windows.h>

__declspec(dllimport) HRESULT WINAPI Mui_GetFontFallbackLanguageList(const WCHAR *locale, SIZE_T capacity, WCHAR *list, SIZE_T *required);

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	return TRUE;
}

__declspec(dllexport) HRESULT forwarded_languages(SIZE_T *required)
{
	WCHAR list[LOCALE_NAME_MAX_LENGTH];
	return Mui_GetFontFallbackLanguageList(L"en-US", ARRAYSIZE(list), list, required);
}
