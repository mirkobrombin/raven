/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: shlwapi's functions about paths and addresses that need no more than their text. */
#include "items.h"
#include <intshcut.h>
#include <wininet.h>

#define TEXT_ROOM INTERNET_MAX_URL_LENGTH

/* ---- addresses ---- */

static const struct { const char *name; UINT kind; } schemes[] = {
	{"ftp", URL_SCHEME_FTP}, {"http", URL_SCHEME_HTTP}, {"gopher", URL_SCHEME_GOPHER}, {"mailto", URL_SCHEME_MAILTO}, {"news", URL_SCHEME_NEWS},
	{"nntp", URL_SCHEME_NNTP}, {"telnet", URL_SCHEME_TELNET}, {"wais", URL_SCHEME_WAIS}, {"file", URL_SCHEME_FILE}, {"mk", URL_SCHEME_MK},
	{"https", URL_SCHEME_HTTPS}, {"shell", URL_SCHEME_SHELL}, {"snews", URL_SCHEME_SNEWS}, {"local", URL_SCHEME_LOCAL},
	{"javascript", URL_SCHEME_JAVASCRIPT}, {"vbscript", URL_SCHEME_VBSCRIPT}, {"about", URL_SCHEME_ABOUT}, {"res", URL_SCHEME_RES},
	{"ms-shell-rooted", URL_SCHEME_MSSHELLROOTED}, {"ms-shell-idlist", URL_SCHEME_MSSHELLIDLIST}, {"hcp", URL_SCHEME_MSHELP},
};

/* The kind of a scheme's name, which may be in either case. */
static UINT scheme_kind(const WCHAR *name, UINT length)
{
	for (int at = 0; at < ARRAYSIZE(schemes); ++at) {
		UINT same = 0;
		while (same < length && schemes[at].name[same] && (name[same] | (name[same] < 0x80 ? 0x20 : 0)) == schemes[at].name[same])
			++same;
		if (same == length && !schemes[at].name[same])
			return schemes[at].kind;
	}
	return URL_SCHEME_UNKNOWN;
}

static BOOL scheme_letter(WCHAR letter)
{
	return (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z') || (letter >= '0' && letter <= '9') || letter == '-' || letter == '+' || letter == '.';
}

/* Where the scheme starts and how long it is; a single letter is a drive. */
static BOOL find_scheme(const WCHAR *address, UINT *start, UINT *length)
{
	UINT from = 0, count = 0;
	if (!StrCmpNIW(address, L"url:", 4))
		from = 4;
	while (scheme_letter(address[from + count]))
		++count;
	*start = from;
	*length = count;
	return address[from + count] == ':' && count > 1;
}

HRESULT WINAPI ParseURLW(LPCWSTR address, PARSEDURLW *parts)
{
	UINT start, length;
	if (parts->cbSize != sizeof *parts)
		return E_INVALIDARG;
	if (!find_scheme(address, &start, &length))
		return URL_E_INVALID_SYNTAX;
	parts->pszProtocol = address + start;
	parts->cchProtocol = length;
	parts->pszSuffix = address + start + length + 1;
	parts->cchSuffix = lstrlenW(parts->pszSuffix);
	parts->nScheme = scheme_kind(address + start, length);
	return S_OK;
}

HRESULT WINAPI ParseURLA(LPCSTR address, PARSEDURLA *parts)
{
	WCHAR text[64];
	UINT start, length;
	int at = 0;
	if (parts->cbSize != sizeof *parts)
		return E_INVALIDARG;
	/* What comes before the first colon after the prefix is all that matters, and only plain letters count there. */
	for (; at < ARRAYSIZE(text) - 1 && address[at]; ++at)
		text[at] = (BYTE)address[at];
	text[at] = 0;
	if (!find_scheme(text, &start, &length))
		return URL_E_INVALID_SYNTAX;
	parts->pszProtocol = address + start;
	parts->cchProtocol = length;
	parts->pszSuffix = address + start + length + 1;
	parts->cchSuffix = lstrlenA(parts->pszSuffix);
	parts->nScheme = scheme_kind(text + start, length);
	return S_OK;
}
