/* The language lists bcp47langs.dll gives WinUI: the application's languages joined by a delimiter, and a delimited list in the form
   SetProcessPreferredUILanguages takes, each name followed by a NUL. Returns 0, or the number of the check that failed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winstring.h>

typedef HRESULT (WINAPI *application_languages)(DWORD, WCHAR, HSTRING *);
typedef HRESULT (WINAPI *mui_form)(WCHAR, HSTRING, DWORD, HSTRING *);

static BOOL same(const WCHAR *left, const WCHAR *right, UINT32 length)
{
	for (UINT32 index = 0; index < length; ++index)
		if (left[index] != right[index])
			return FALSE;
	return TRUE;
}

int raven_entry(void)
{
	HMODULE module = LoadLibraryW(L"bcp47langs.dll");
	application_languages languages = module ? (application_languages)(void *)GetProcAddress(module, "GetApplicationLanguages") : NULL;
	mui_form as_mui = module ? (mui_form)(void *)GetProcAddress(module, "LanguageListAsMuiForm") : NULL;
	static const WCHAR delimited[] = L"en-US;;it-IT", expected[] = L"en-US\0it-IT";
	WCHAR preferred[256];
	ULONG count = 0, size = ARRAYSIZE(preferred);
	HSTRING list = NULL, input = NULL, form = NULL;
	UINT32 length = 0, first = 0;
	if (!languages || !as_mui)
		return 1;
	/* The application's languages are the user's preferred UI languages, the first of them first. */
	if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, preferred, &size) || !count || languages(0, L';', &list) != S_OK)
		return 2;
	const WCHAR *text = WindowsGetStringRawBuffer(list, &length);
	while (preferred[first])
		++first;
	if (length < first || !same(text, preferred, first) || (length > first && text[first] != L';'))
		return 3;
	/* Empty names in the list are dropped, and every name is followed by a NUL. */
	if (WindowsCreateString(delimited, ARRAYSIZE(delimited) - 1, &input) != S_OK || as_mui(L';', input, 0, &form) != S_OK)
		return 4;
	text = WindowsGetStringRawBuffer(form, &length);
	if (length != ARRAYSIZE(expected) || !same(text, expected, length))
		return 5;
	if (languages(0, L';', NULL) != E_INVALIDARG || as_mui(L';', input, 0, NULL) != E_INVALIDARG)
		return 6;
	WindowsDeleteString(list);
	WindowsDeleteString(input);
	WindowsDeleteString(form);
	return 0;
}
