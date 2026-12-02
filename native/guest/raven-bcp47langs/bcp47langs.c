/* SPDX-License-Identifier: MIT */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winstring.h>

__declspec(dllexport) HRESULT WINAPI GetFontFallbackLanguageList(const WCHAR *locale, size_t capacity, WCHAR *list, size_t *required)
{
	if (!capacity || !list || !required)
		return E_INVALIDARG;

	/* The locale APIs currently resolve to the one language configured in Raven. */
	WCHAR name[LOCALE_NAME_MAX_LENGTH];
	const int length = locale ? ResolveLocaleName(locale, name, ARRAYSIZE(name)) : GetUserDefaultLocaleName(name, ARRAYSIZE(name));
	if (length <= 1)
		return E_INVALIDARG;

	*required = (size_t)length;
	if (capacity < *required)
		return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
	for (int index = 0; index < length; ++index)
		list[index] = name[index];
	return S_OK;
}

/* GetApplicationLanguages(flags, delimiter, languages): the languages an application shows itself in, the user's preferred UI languages
   in their order, joined by the delimiter. */
__declspec(dllexport) HRESULT WINAPI GetApplicationLanguages(DWORD flags, WCHAR delimiter, HSTRING *languages)
{
	WCHAR list[512];
	ULONG count = 0, size = ARRAYSIZE(list);
	if (!languages)
		return E_INVALIDARG;
	*languages = NULL;
	if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, list, &size) || !count || size < 2)
		return E_FAIL;

	/* The names end with two NULs, and each NUL between them becomes the delimiter. */
	const UINT32 length = size - 2;
	for (UINT32 index = 0; index < length; ++index)
		if (!list[index])
			list[index] = delimiter;
	return WindowsCreateString(list, length, languages);
}

/* LanguageListAsMuiForm(delimiter, languages, flags, form): a delimited list of language names as the MUI functions take one, each name
   followed by a NUL and empty names dropped. Raven names every language by its tag, which is also its MUI name. */
__declspec(dllexport) HRESULT WINAPI LanguageListAsMuiForm(WCHAR delimiter, HSTRING languages, DWORD flags, HSTRING *form)
{
	if (!form)
		return E_INVALIDARG;
	*form = NULL;
	UINT32 length = 0, used = 0;
	const WCHAR *text = WindowsGetStringRawBuffer(languages, &length);
	WCHAR *names = HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(WCHAR));
	if (!names)
		return E_OUTOFMEMORY;
	for (UINT32 index = 0; index < length; ++index) {
		if (text[index] != delimiter)
			names[used++] = text[index];
		else if (used && names[used - 1])
			names[used++] = 0;
	}
	if (used && names[used - 1])
		names[used++] = 0;
	const HRESULT result = WindowsCreateString(names, used, form);
	HeapFree(GetProcessHeap(), 0, names);
	return result;
}
