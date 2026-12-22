/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "internet.h"
#include <shlwapi.h>

/* URLs: taken apart, put together, and brought into their canonical form by shlwapi. */

static const struct { const WCHAR *name; INTERNET_SCHEME scheme; INTERNET_PORT port; } schemes[] = {
	{L"ftp", INTERNET_SCHEME_FTP, INTERNET_DEFAULT_FTP_PORT}, {L"gopher", INTERNET_SCHEME_GOPHER, INTERNET_DEFAULT_GOPHER_PORT},
	{L"http", INTERNET_SCHEME_HTTP, INTERNET_DEFAULT_HTTP_PORT}, {L"https", INTERNET_SCHEME_HTTPS, INTERNET_DEFAULT_HTTPS_PORT},
	{L"file", INTERNET_SCHEME_FILE, 0}, {L"news", INTERNET_SCHEME_NEWS, 0}, {L"mailto", INTERNET_SCHEME_MAILTO, 0},
	{L"socks", INTERNET_SCHEME_SOCKS, INTERNET_DEFAULT_SOCKS_PORT}, {L"javascript", INTERNET_SCHEME_JAVASCRIPT, 0},
	{L"vbscript", INTERNET_SCHEME_VBSCRIPT, 0}, {L"res", INTERNET_SCHEME_RES, 0},
};

/* Where the parts of a URL start and end in its text. */
struct part {
	DWORD start, end;
};

struct parts {
	struct part scheme, host, user, password, path, extra;
	INTERNET_SCHEME number;
	INTERNET_PORT port;
};

static DWORD find_parts(const WCHAR *text, DWORD length, struct parts *parts)
{
	DWORD at = 0, end, host_end, sign;
	memset(parts, 0, sizeof *parts);
	while (at < length && text[at] != L':' && text[at] != L'/' && text[at] != L'?' && text[at] != L'#')
		++at;
	if (!at || at == length || text[at] != L':')
		return ERROR_INTERNET_UNRECOGNIZED_SCHEME;
	parts->scheme.end = at;
	parts->number = INTERNET_SCHEME_UNKNOWN;
	for (DWORD index = 0; index < ARRAYSIZE(schemes); ++index)
		if ((DWORD)lstrlenW(schemes[index].name) == at && CompareStringOrdinal(text, at, schemes[index].name, at, TRUE) == CSTR_EQUAL) {
			parts->number = schemes[index].scheme;
			parts->port = schemes[index].port;
		}
	++at;
	if (at + 1 < length && text[at] == L'/' && text[at + 1] == L'/') {
		at += 2;
		for (end = at; end < length && text[end] != L'/' && text[end] != L'?' && text[end] != L'#'; ++end)
			;
		/* A name and a password come before the last at sign. */
		for (sign = end; sign > at && text[sign - 1] != L'@'; --sign)
			;
		if (sign > at) {
			parts->user.start = parts->user.end = at;
			while (parts->user.end < sign - 1 && text[parts->user.end] != L':')
				++parts->user.end;
			parts->password.start = parts->user.end < sign - 1 ? parts->user.end + 1 : sign - 1;
			parts->password.end = sign - 1;
			at = sign;
		}
		/* A port follows the last colon, outside the brackets of an IPv6 address. */
		for (host_end = end; host_end > at && text[host_end - 1] != L':' && text[host_end - 1] != L']'; --host_end)
			;
		if (host_end > at && text[host_end - 1] == L':') {
			ULONGLONG port = 0;
			for (DWORD digit = host_end; digit < end; ++digit) {
				if (text[digit] < L'0' || text[digit] > L'9' || port > 65535)
					return ERROR_INTERNET_INVALID_URL;
				port = port * 10 + (text[digit] - L'0');
			}
			if (port > 65535)
				return ERROR_INTERNET_INVALID_URL;
			if (host_end < end)
				parts->port = (INTERNET_PORT)port;
			--host_end;
		} else {
			host_end = end;
		}
		parts->host.start = at;
		parts->host.end = host_end;
		if (at == host_end && parts->number != INTERNET_SCHEME_FILE && parts->number != INTERNET_SCHEME_UNKNOWN)
			return ERROR_INTERNET_INVALID_URL;
		at = end;
	} else if (parts->number == INTERNET_SCHEME_HTTP || parts->number == INTERNET_SCHEME_HTTPS || parts->number == INTERNET_SCHEME_FTP) {
		return ERROR_INTERNET_INVALID_URL;
	}
	parts->path.start = at;
	while (at < length && text[at] != L'?' && text[at] != L'#')
		++at;
	parts->path.end = parts->extra.start = at;
	parts->extra.end = length;
	return 0;
}

/* ---- the parts as the other files use them ---- */

static WCHAR *decoded_part(const WCHAR *text, struct part part)
{
	WCHAR *copy;
	if (part.start == part.end)
		return NULL;
	copy = copy_part(text + part.start, part.end - part.start);
	if (copy)
		UrlUnescapeW(copy, NULL, NULL, URL_UNESCAPE_INPLACE);
	return copy;
}

DWORD split_url(const WCHAR *text, struct url *url)
{
	struct parts parts;
	const DWORD length = lstrlenW(text), error = find_parts(text, length, &parts);
	DWORD end = parts.path.end;
	memset(url, 0, sizeof *url);
	if (error)
		return error;
	/* What follows a number sign is for the program, not for the server. */
	while (end < length && text[end] != L'#')
		++end;
	url->scheme = parts.number;
	url->port = parts.port;
	url->host = copy_part(text + parts.host.start, parts.host.end - parts.host.start);
	url->user = decoded_part(text, parts.user);
	url->password = decoded_part(text, parts.password);
	if (end == parts.path.start || text[parts.path.start] == L'?') {
		struct text path = {0};
		add_text(&path, L"/");
		add_part(&path, text + parts.path.start, end - parts.path.start);
		url->path = path.data;
	} else {
		url->path = copy_part(text + parts.path.start, end - parts.path.start);
	}
	return url->host && url->path ? 0 : ERROR_NOT_ENOUGH_MEMORY;
}

void clear_url(struct url *url)
{
	give_back(url->host);
	give_back(url->user);
	give_back(url->password);
	give_back(url->path);
	memset(url, 0, sizeof *url);
}

/* ---- InternetCrackUrl ---- */

static DWORD decode_in_place(void *text, DWORD length, BOOL wide)
{
	if (wide)
		UrlUnescapeW(text, NULL, NULL, URL_UNESCAPE_INPLACE);
	else
		UrlUnescapeA(text, NULL, NULL, URL_UNESCAPE_INPLACE);
	return wide ? lstrlenW(text) : lstrlenA(text);
}

/* A part is copied when the program gave a buffer, pointed at inside the URL when it gave only a length, and left alone when both are zero. */
static BOOL give_part(const void *text, struct part part, void **pointer, DWORD *room, BOOL wide, BOOL decode)
{
	const DWORD length = part.end - part.start, unit = wide ? sizeof(WCHAR) : 1;
	const BYTE *const start = (const BYTE *)text + (SIZE_T)part.start * unit;
	if (!*pointer) {
		if (*room) {
			*pointer = length ? (void *)start : NULL;
			*room = length;
		}
		return TRUE;
	}
	if (*room < length + 1) {
		*room = length + 1;
		return FALSE;
	}
	memcpy(*pointer, start, length * unit);
	if (wide)
		((WCHAR *)*pointer)[length] = 0;
	else
		((char *)*pointer)[length] = 0;
	*room = decode ? decode_in_place(*pointer, length, wide) : length;
	return TRUE;
}

/* The two forms of the structure differ only in what their pointers point at. */
static BOOL crack(const void *text, const WCHAR *units, DWORD length, DWORD flags, URL_COMPONENTSW *out, BOOL wide)
{
	const BOOL decode = (flags & (ICU_DECODE | ICU_ESCAPE)) != 0;
	struct parts parts;
	const DWORD error = find_parts(units, length, &parts);
	BOOL fits;
	if (error)
		return fail(error);
	/* A program that does not ask for the extra information gets it with the path, as it sends the path on. */
	if (!out->lpszExtraInfo && !out->dwExtraInfoLength)
		parts.path.end = length;
	fits = give_part(text, parts.scheme, (void **)&out->lpszScheme, &out->dwSchemeLength, wide, FALSE);
	fits &= give_part(text, parts.host, (void **)&out->lpszHostName, &out->dwHostNameLength, wide, decode);
	fits &= give_part(text, parts.user, (void **)&out->lpszUserName, &out->dwUserNameLength, wide, decode);
	fits &= give_part(text, parts.password, (void **)&out->lpszPassword, &out->dwPasswordLength, wide, decode);
	fits &= give_part(text, parts.path, (void **)&out->lpszUrlPath, &out->dwUrlPathLength, wide, decode);
	fits &= give_part(text, parts.extra, (void **)&out->lpszExtraInfo, &out->dwExtraInfoLength, wide, decode);
	out->nScheme = parts.number;
	out->nPort = parts.port;
	return fits ? TRUE : fail(ERROR_INSUFFICIENT_BUFFER);
}

BOOL WINAPI InternetCrackUrlW(LPCWSTR text, DWORD length, DWORD flags, URL_COMPONENTSW *out)
{
	if (!text || !out || out->dwStructSize != sizeof *out)
		return fail(ERROR_INVALID_PARAMETER);
	return crack(text, text, length ? length : (DWORD)lstrlenW(text), flags, out, TRUE);
}

BOOL WINAPI InternetCrackUrlA(LPCSTR text, DWORD length, DWORD flags, URL_COMPONENTSA *out)
{
	WCHAR *units;
	BOOL result;
	DWORD error;
	if (!text || !out || out->dwStructSize != sizeof *out)
		return fail(ERROR_INVALID_PARAMETER);
	if (!length)
		length = lstrlenA(text);
	units = take((length + 1) * sizeof(WCHAR));
	if (!units)
		return fail(ERROR_NOT_ENOUGH_MEMORY);
	/* One unit for each byte, so that the places found are those in the program's text. */
	for (DWORD index = 0; index < length; ++index)
		units[index] = (BYTE)text[index];
	result = crack(text, units, length, flags, (URL_COMPONENTSW *)out, FALSE);
	error = GetLastError();
	give_back(units);
	SetLastError(error);
	return result;
}

/* ---- InternetCreateUrl ---- */

static void add_component(struct text *url, const WCHAR *start, DWORD length)
{
	if (start)
		add_part(url, start, length ? length : (DWORD)lstrlenW(start));
}

static WCHAR *create_url(const URL_COMPONENTSW *parts, DWORD flags)
{
	INTERNET_SCHEME scheme = parts->nScheme;
	INTERNET_PORT usual = 0;
	struct text url = {0};
	const WCHAR *name = NULL;
	if (parts->lpszScheme)
		add_component(&url, parts->lpszScheme, parts->dwSchemeLength);
	else if (scheme == INTERNET_SCHEME_DEFAULT)
		scheme = INTERNET_SCHEME_HTTP;
	for (DWORD index = 0; index < ARRAYSIZE(schemes); ++index)
		if (parts->lpszScheme ? !lstrcmpiW(url.data, schemes[index].name) : schemes[index].scheme == scheme) {
			name = schemes[index].name;
			usual = schemes[index].port;
			scheme = schemes[index].scheme;
		}
	if (!parts->lpszScheme)
		add_text(&url, name);
	add_text(&url, scheme == INTERNET_SCHEME_MAILTO || scheme == INTERNET_SCHEME_NEWS || scheme == INTERNET_SCHEME_JAVASCRIPT ||
		scheme == INTERNET_SCHEME_VBSCRIPT ? L":" : L"://");
	if (parts->lpszHostName) {
		if (parts->lpszUserName) {
			add_component(&url, parts->lpszUserName, parts->dwUserNameLength);
			if (parts->lpszPassword) {
				add_text(&url, L":");
				add_component(&url, parts->lpszPassword, parts->dwPasswordLength);
			}
			add_text(&url, L"@");
		}
		add_component(&url, parts->lpszHostName, parts->dwHostNameLength);
		if (parts->nPort && parts->nPort != usual) {
			add_text(&url, L":");
			add_number(&url, parts->nPort);
		}
		if (parts->lpszUrlPath && parts->lpszUrlPath[0] && parts->lpszUrlPath[0] != L'/')
			add_text(&url, L"/");
	}
	if (parts->lpszUrlPath)
		add_component(&url, parts->lpszUrlPath, parts->dwUrlPathLength);
	if (parts->lpszExtraInfo)
		add_component(&url, parts->lpszExtraInfo, parts->dwExtraInfoLength);
	if (flags & ICU_ESCAPE) {
		WCHAR escaped[INTERNET_MAX_URL_LENGTH];
		DWORD size = ARRAYSIZE(escaped);
		if (SUCCEEDED(UrlEscapeW(url.data, escaped, &size, URL_ESCAPE_SPACES_ONLY))) {
			give_back(url.data);
			return copy_text(escaped);
		}
	}
	return url.data;
}

BOOL WINAPI InternetCreateUrlW(URL_COMPONENTSW *parts, DWORD flags, LPWSTR buffer, DWORD *size)
{
	WCHAR *url;
	BOOL result;
	if (!parts || parts->dwStructSize != sizeof *parts || !size)
		return fail(ERROR_INVALID_PARAMETER);
	url = create_url(parts, flags);
	result = url ? give_text(url, buffer, size, TRUE, TRUE) : fail(ERROR_NOT_ENOUGH_MEMORY);
	give_back(url);
	return result;
}

BOOL WINAPI InternetCreateUrlA(URL_COMPONENTSA *parts, DWORD flags, LPSTR buffer, DWORD *size)
{
	URL_COMPONENTSW wide = {sizeof wide};
	WCHAR *url;
	BOOL result;
	if (!parts || parts->dwStructSize != sizeof *parts || !size)
		return fail(ERROR_INVALID_PARAMETER);
	wide.nScheme = parts->nScheme;
	wide.nPort = parts->nPort;
	/* The converted texts are whole, so their lengths stay zero. */
#define WIDE(text, length) (parts->text ? widen_part(parts->text, parts->length ? parts->length : (DWORD)-1) : NULL)
	wide.lpszScheme = WIDE(lpszScheme, dwSchemeLength);
	wide.lpszHostName = WIDE(lpszHostName, dwHostNameLength);
	wide.lpszUserName = WIDE(lpszUserName, dwUserNameLength);
	wide.lpszPassword = WIDE(lpszPassword, dwPasswordLength);
	wide.lpszUrlPath = WIDE(lpszUrlPath, dwUrlPathLength);
	wide.lpszExtraInfo = WIDE(lpszExtraInfo, dwExtraInfoLength);
#undef WIDE
	url = create_url(&wide, flags);
	result = url ? give_text(url, buffer, size, FALSE, TRUE) : fail(ERROR_NOT_ENOUGH_MEMORY);
	give_back(url);
	give_back(wide.lpszScheme);
	give_back(wide.lpszHostName);
	give_back(wide.lpszUserName);
	give_back(wide.lpszPassword);
	give_back(wide.lpszUrlPath);
	give_back(wide.lpszExtraInfo);
	return result;
}

/* ---- canonical forms ---- */

/* The flags of the two libraries have the same numbers, except that WinINet encodes unless told not to and shlwapi only when told to. */
static DWORD shell_flags(DWORD flags)
{
	const DWORD same = URL_NO_META | URL_ESCAPE_SPACES_ONLY | URL_UNESCAPE | URL_BROWSER_MODE | URL_ESCAPE_PERCENT;
	return URL_WININET_COMPATIBILITY | (flags & same) | (flags & ICU_NO_ENCODE ? 0 : URL_ESCAPE_UNSAFE) | (flags & ICU_ESCAPE ? URL_UNESCAPE : 0);
}

static BOOL answer(HRESULT result)
{
	if (SUCCEEDED(result))
		return TRUE;
	return fail(result == E_POINTER ? ERROR_INSUFFICIENT_BUFFER : result == E_INVALIDARG ? ERROR_INVALID_PARAMETER : ERROR_INTERNET_INVALID_URL);
}

BOOL WINAPI InternetCanonicalizeUrlW(LPCWSTR url, LPWSTR buffer, DWORD *size, DWORD flags)
{
	return answer(UrlCanonicalizeW(url, buffer, size, shell_flags(flags)));
}

BOOL WINAPI InternetCanonicalizeUrlA(LPCSTR url, LPSTR buffer, DWORD *size, DWORD flags)
{
	return answer(UrlCanonicalizeA(url, buffer, size, shell_flags(flags)));
}

BOOL WINAPI InternetCombineUrlW(LPCWSTR base, LPCWSTR relative, LPWSTR buffer, DWORD *size, DWORD flags)
{
	return answer(UrlCombineW(base, relative, buffer, size, shell_flags(flags)));
}

BOOL WINAPI InternetCombineUrlA(LPCSTR base, LPCSTR relative, LPSTR buffer, DWORD *size, DWORD flags)
{
	return answer(UrlCombineA(base, relative, buffer, size, shell_flags(flags)));
}
