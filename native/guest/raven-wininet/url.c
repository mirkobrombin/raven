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
