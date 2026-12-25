/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* url.dll: addresses opened by the program the user chose for them, under the names shortcuts and rundll32 use. */
#include <windows.h>
#include <shellapi.h>

#define EXPORT __declspec(dllexport)

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved) { return TRUE; }

static void open_address(HWND window, const char *address, int show)
{
	char name[MAX_PATH];
	int length = 0;
	/* rundll32 hands the rest of its line, with the quotes that stand around the address. */
	if (address && *address == '"') {
		for (++address; *address && *address != '"' && length + 1 < (int)sizeof name; ++address)
			name[length++] = *address;
		name[length] = 0;
		address = name;
	}
	if (address && *address)
		ShellExecuteA(window, NULL, address, NULL, NULL, show ? show : SW_SHOWNORMAL);
}

EXPORT void WINAPI OpenURLA(HWND window, HINSTANCE module, const char *shortcut, int show) { open_address(window, shortcut, show); }
EXPORT void WINAPI OpenURL(HWND window, HINSTANCE module, const char *shortcut, int show) { open_address(window, shortcut, show); }
EXPORT void WINAPI FileProtocolHandlerA(HWND window, HINSTANCE module, const char *address, int show) { open_address(window, address, show); }
EXPORT void WINAPI FileProtocolHandler(HWND window, HINSTANCE module, const char *address, int show) { open_address(window, address, show); }
EXPORT void WINAPI TelnetProtocolHandlerA(HWND window, HINSTANCE module, const char *address, int show) { open_address(window, address, show); }
EXPORT void WINAPI TelnetProtocolHandler(HWND window, HINSTANCE module, const char *address, int show) { open_address(window, address, show); }
EXPORT void WINAPI MailToProtocolHandler(HWND window, HINSTANCE module, const char *address, int show) { open_address(window, address, show); }
EXPORT BOOL WINAPI InetIsOffline(DWORD flags) { return FALSE; }

/* The dialog that ties a type of files to a program is the host's own. */
EXPORT HRESULT WINAPI AddMIMEFileTypesPS(void *page, void *header) { return E_NOTIMPL; }
EXPORT HRESULT WINAPI MIMEAssociationDialogA(HWND owner, DWORD flags, const char *file, const char *type, char *chosen, UINT size) { return S_FALSE; }
EXPORT HRESULT WINAPI MIMEAssociationDialogW(HWND owner, DWORD flags, const WCHAR *file, const WCHAR *type, WCHAR *chosen, UINT size) { return S_FALSE; }
EXPORT HRESULT WINAPI URLAssociationDialogA(HWND owner, DWORD flags, const char *file, const char *address, char *chosen, UINT size) { return S_FALSE; }
EXPORT HRESULT WINAPI URLAssociationDialogW(HWND owner, DWORD flags, const WCHAR *file, const WCHAR *address, WCHAR *chosen, UINT size) { return S_FALSE; }

static HRESULT scheme_of(const WCHAR *address, WCHAR **out, DWORD flags)
{
	static const struct { const WCHAR *begins, *scheme; } guesses[] = {{L"www.", L"http://"}, {L"ftp.", L"ftp://"}, {L"gopher.", L"gopher://"}};
	const WCHAR *at, *scheme = NULL;
	int index;
	for (at = address; *at && *at != ':' && *at != '/' && *at != '\\'; ++at)
		;
	if (*at == ':')
		return S_FALSE;
	for (index = 0; index < (int)ARRAYSIZE(guesses) && !scheme; ++index) {
		const int length = lstrlenW(guesses[index].begins);
		if (lstrlenW(address) > length && CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, address, length, guesses[index].begins, length) == CSTR_EQUAL)
			scheme = guesses[index].scheme;
	}
	/* Without a guess the scheme is the usual one, when the caller takes it. */
	if (!scheme && !(flags & 1))
		return S_FALSE;
	if (!scheme)
		scheme = L"http://";
	*out = LocalAlloc(LPTR, ((SIZE_T)lstrlenW(scheme) + lstrlenW(address) + 1) * sizeof **out);
	if (!*out)
		return E_OUTOFMEMORY;
	lstrcpyW(*out, scheme);
	lstrcatW(*out, address);
	return S_OK;
}

/* The caller frees the address with LocalFree. */
EXPORT HRESULT WINAPI TranslateURLW(const WCHAR *address, DWORD flags, WCHAR **out)
{
	if (!address || !out)
		return E_INVALIDARG;
	*out = NULL;
	return scheme_of(address, out, flags);
}

EXPORT HRESULT WINAPI TranslateURLA(const char *address, DWORD flags, char **out)
{
	const int length = address ? MultiByteToWideChar(CP_ACP, 0, address, -1, NULL, 0) : 0;
	WCHAR *wide = length ? LocalAlloc(LPTR, length * sizeof *wide) : NULL, *made = NULL;
	HRESULT result = E_INVALIDARG;
	if (out)
		*out = NULL;
	if (wide && out) {
		MultiByteToWideChar(CP_ACP, 0, address, -1, wide, length);
		if ((result = scheme_of(wide, &made, flags)) == S_OK) {
			const int size = WideCharToMultiByte(CP_ACP, 0, made, -1, NULL, 0, NULL, NULL);
			if ((*out = LocalAlloc(LPTR, size)))
				WideCharToMultiByte(CP_ACP, 0, made, -1, *out, size, NULL, NULL);
			else
				result = E_OUTOFMEMORY;
		}
	}
	LocalFree(made);
	LocalFree(wide);
	return result;
}
