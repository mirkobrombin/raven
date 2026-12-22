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

/* The "host:port" of the proxy for a request, or null when the server is reached directly. */
WCHAR *proxy_for(struct handle *request)
{
	const struct handle *session = session_of(request);
	const WCHAR *scheme = request->flags & INTERNET_FLAG_SECURE ? L"https" : L"http";
	WCHAR proxy[1024], bypass[2048];
	if (session->access == INTERNET_OPEN_TYPE_PROXY)
		return bypassed(request->host, session->bypass) ? NULL : pick(session->proxy, scheme);
	if (session->access == INTERNET_OPEN_TYPE_DIRECT || !user_proxy(proxy, ARRAYSIZE(proxy), bypass, ARRAYSIZE(bypass)) || bypassed(request->host, bypass))
		return NULL;
	return pick(proxy, scheme);
}

/* Whether the user reaches a host without the proxy. */
BOOL WINAPI IsHostInProxyBypassList(INTERNET_SCHEME scheme, LPCSTR host, DWORD length)
{
	WCHAR proxy[1024], bypass[2048] = L"", *wide = widen_part(host, length);
	BOOL found;
	user_proxy(proxy, ARRAYSIZE(proxy), bypass, ARRAYSIZE(bypass));
	found = wide && bypassed(wide, bypass);
	give_back(wide);
	return found;
}

/* ---- the options ---- */

/* INTERNET_PROXY_INFO with its texts behind it. */
BOOL give_proxy(struct handle *session, void *buffer, DWORD *size, BOOL wide)
{
	WCHAR proxy[1024] = L"", bypass[2048] = L"";
	const WCHAR *texts[2] = {NULL, NULL};
	DWORD access = INTERNET_OPEN_TYPE_DIRECT, needed = sizeof(INTERNET_PROXY_INFO), lengths[2] = {0, 0};
	INTERNET_PROXY_INFO *out = buffer;
	BYTE *at;
	if (session && session->access == INTERNET_OPEN_TYPE_PROXY) {
		access = INTERNET_OPEN_TYPE_PROXY;
		texts[0] = session->proxy;
		texts[1] = session->bypass;
	} else if ((!session || session->access != INTERNET_OPEN_TYPE_DIRECT) && user_proxy(proxy, ARRAYSIZE(proxy), bypass, ARRAYSIZE(bypass))) {
		access = INTERNET_OPEN_TYPE_PROXY;
		texts[0] = proxy;
		texts[1] = bypass[0] ? bypass : NULL;
	}
	for (int index = 0; index < 2; ++index)
		if (texts[index]) {
			lengths[index] = wide ? (lstrlenW(texts[index]) + 1) * sizeof(WCHAR) : WideCharToMultiByte(CP_ACP, 0, texts[index], -1, NULL, 0, NULL, NULL);
			needed += lengths[index];
		}
	if (!buffer || *size < needed) {
		*size = needed;
		return fail(ERROR_INSUFFICIENT_BUFFER);
	}
	at = (BYTE *)(out + 1);
	out->dwAccessType = access;
	for (int index = 0; index < 2; ++index) {
		if (texts[index] && wide)
			memcpy(at, texts[index], lengths[index]);
		else if (texts[index])
			WideCharToMultiByte(CP_ACP, 0, texts[index], -1, (char *)at, lengths[index], NULL, NULL);
		*(index ? (void **)&out->lpszProxyBypass : (void **)&out->lpszProxy) = texts[index] ? at : NULL;
		at += lengths[index];
	}
	*size = needed;
	return TRUE;
}

BOOL take_proxy(struct handle *session, const INTERNET_PROXY_INFO *in, BOOL wide)
{
	WCHAR *proxy, *bypass;
	if (!session)
		return TRUE;
	proxy = wide ? copy_text((const WCHAR *)in->lpszProxy) : widen((const char *)in->lpszProxy);
	bypass = wide ? copy_text((const WCHAR *)in->lpszProxyBypass) : widen((const char *)in->lpszProxyBypass);
	if (in->dwAccessType == INTERNET_OPEN_TYPE_PROXY && (!proxy || !proxy[0])) {
		give_back(proxy);
		give_back(bypass);
		return fail(ERROR_INVALID_PARAMETER);
	}
	session->access = in->dwAccessType;
	give_back(session->proxy);
	give_back(session->bypass);
	session->proxy = proxy;
	session->bypass = bypass;
	return TRUE;
}

/* The texts of INTERNET_PER_CONN_OPTION are the program's to free. */
static BOOL give_option_text(const WCHAR *text, void **out, BOOL wide)
{
	const DWORD size = wide ? (lstrlenW(text) + 1) * sizeof(WCHAR) : WideCharToMultiByte(CP_ACP, 0, text, -1, NULL, 0, NULL, NULL);
	*out = text[0] ? GlobalAlloc(GMEM_FIXED, size) : NULL;
	if (!*out)
		return !text[0];
	if (wide)
		memcpy(*out, text, size);
	else
		WideCharToMultiByte(CP_ACP, 0, text, -1, *out, size, NULL, NULL);
	return TRUE;
}

BOOL connection_options(void *buffer, BOOL set, BOOL wide)
{
	INTERNET_PER_CONN_OPTION_LISTW *list = buffer;
	WCHAR text[2048];
	BOOL done = TRUE;
	HKEY key;
	if (!list || (list->dwOptionCount && !list->pOptions))
		return fail(ERROR_INVALID_PARAMETER);
	if (RegCreateKeyExW(HKEY_CURRENT_USER, settings, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &key, NULL))
		return fail(ERROR_ACCESS_DENIED);
	for (DWORD index = 0; done && index < list->dwOptionCount; ++index) {
		INTERNET_PER_CONN_OPTIONW *option = &list->pOptions[index];
		const WCHAR *const name = option->dwOption == INTERNET_PER_CONN_PROXY_SERVER ? L"ProxyServer" :
			option->dwOption == INTERNET_PER_CONN_PROXY_BYPASS ? L"ProxyOverride" :
			option->dwOption == INTERNET_PER_CONN_AUTOCONFIG_URL ? L"AutoConfigURL" : NULL;
		DWORD enabled = 0, size = sizeof enabled;
		if (name && set) {
			WCHAR *value = !option->Value.pszValue ? NULL : wide ? copy_text(option->Value.pszValue) : widen((const char *)option->Value.pszValue);
			if (value && value[0])
				RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)value, (lstrlenW(value) + 1) * sizeof(WCHAR));
			else
				RegDeleteValueW(key, name);
			give_back(value);
		} else if (name) {
			read_setting(key, name, text, ARRAYSIZE(text));
			done = give_option_text(text, (void **)&option->Value.pszValue, wide);
		} else if (option->dwOption == INTERNET_PER_CONN_FLAGS && set) {
			enabled = (option->Value.dwValue & PROXY_TYPE_PROXY) != 0;
			RegSetValueExW(key, L"ProxyEnable", 0, REG_DWORD, (const BYTE *)&enabled, sizeof enabled);
			if (!(option->Value.dwValue & PROXY_TYPE_AUTO_PROXY_URL))
				RegDeleteValueW(key, L"AutoConfigURL");
		} else if (option->dwOption == INTERNET_PER_CONN_FLAGS) {
			RegQueryValueExW(key, L"ProxyEnable", NULL, NULL, (BYTE *)&enabled, &size);
			option->Value.dwValue = PROXY_TYPE_DIRECT | (enabled ? PROXY_TYPE_PROXY : 0) |
				(read_setting(key, L"AutoConfigURL", text, ARRAYSIZE(text)) ? PROXY_TYPE_AUTO_PROXY_URL : 0);
		} else if (!set) {
			option->Value.ftValue.dwLowDateTime = option->Value.ftValue.dwHighDateTime = 0;
		}
		if (!done)
			list->dwOptionError = index;
	}
	RegCloseKey(key);
	return done ? TRUE : fail(ERROR_NOT_ENOUGH_MEMORY);
}
