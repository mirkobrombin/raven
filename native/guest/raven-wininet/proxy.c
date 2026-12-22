/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "internet.h"

/* The proxy a request goes through: the session's own, or the user's of the Internet Settings. */

static const WCHAR settings[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings";

static BOOL read_setting(HKEY key, const WCHAR *name, WCHAR *out, DWORD room)
{
	DWORD size = (room - 1) * sizeof(WCHAR), type;
	out[0] = 0;
	if (RegQueryValueExW(key, name, NULL, &type, (BYTE *)out, &size) || type != REG_SZ)
		return FALSE;
	out[size / sizeof(WCHAR)] = 0;
	return out[0] != 0;
}

/* The user's proxy and the hosts that are reached without it. */
static BOOL user_proxy(WCHAR *proxy, DWORD proxy_room, WCHAR *bypass, DWORD bypass_room)
{
	DWORD enabled = 0, size = sizeof enabled;
	BOOL found;
	HKEY key;
	if (RegOpenKeyExW(HKEY_CURRENT_USER, settings, 0, KEY_READ, &key))
		return FALSE;
	found = !RegQueryValueExW(key, L"ProxyEnable", NULL, NULL, (BYTE *)&enabled, &size) && enabled && read_setting(key, L"ProxyServer", proxy, proxy_room);
	read_setting(key, L"ProxyOverride", bypass, bypass_room);
	RegCloseKey(key);
	return found;
}

/* Whether a host matches a pattern in which a star stands for any characters. */
static BOOL matches(const WCHAR *text, const WCHAR *pattern, const WCHAR *end)
{
	for (; pattern < end; ++pattern, ++text) {
		if (*pattern == L'*') {
			for (++pattern;; ++text) {
				if (matches(text, pattern, end))
					return TRUE;
				if (!*text)
					return FALSE;
			}
		}
		if (!*text || (*text | (*text >= L'A' && *text <= L'Z' ? 32 : 0)) != (*pattern | (*pattern >= L'A' && *pattern <= L'Z' ? 32 : 0)))
			return FALSE;
	}
	return !*text;
}

static BOOL is_separator(WCHAR character)
{
	return character == L';' || character == L' ' || character == L',';
}

static BOOL bypassed(const WCHAR *host, const WCHAR *list)
{
	while (list && *list) {
		const WCHAR *end = list;
		while (*end && !is_separator(*end))
			++end;
		if (end > list && (matches(host, list, end) || (end - list == 7 && starts_with(list, L"<local>") && !find_character(host, L'.'))))
			return TRUE;
		list = *end ? end + 1 : end;
	}
	return FALSE;
}

/* The entry of a list of proxies for a scheme: "host:port" for all of them, or "http=host:port". */
static WCHAR *pick(const WCHAR *list, const WCHAR *scheme)
{
	const int length = lstrlenW(scheme);
	while (*list) {
		const WCHAR *end = list, *equals;
		while (*end && !is_separator(*end))
			++end;
		for (equals = list; equals < end && *equals != L'='; ++equals)
			;
		if (end > list && (equals == end || (equals - list == length && starts_with(list, scheme)))) {
			const WCHAR *start = equals == end ? list : equals + 1;
			for (const WCHAR *at = start; at + 2 < end; ++at)
				if (at[0] == L':' && at[1] == L'/' && at[2] == L'/')
					start = at + 3;
			while (end > start && end[-1] == L'/')
				--end;
			return copy_part(start, end - start);
		}
		list = *end ? end + 1 : end;
	}
	return NULL;
}
