/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "internet.h"
#include <shlobj.h>

/* The cookies of the user. Those with an end date are kept in a file that the processes share: whoever changes one reads the file again
 * first, under a mutex, and whoever asks for one reads it again when it changed. */

struct cookie {
	struct cookie *next;
	WCHAR *domain, *path, *name, *value;
	FILETIME expires;
	BOOL lasting, secure, hidden, host_only;
};

static SRWLOCK lock = SRWLOCK_INIT;
static struct cookie *cookies;
static FILETIME read_at;

static void drop(struct cookie *cookie)
{
	give_back(cookie->domain);
	give_back(cookie->path);
	give_back(cookie->name);
	give_back(cookie->value);
	give_back(cookie);
}

static BOOL store_file(WCHAR *file)
{
	if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE, NULL, 0, file)))
		return FALSE;
	lstrcatW(file, L"\\Microsoft\\Windows\\INetCookies");
	SHCreateDirectoryExW(NULL, file, NULL);
	lstrcatW(file, L"\\cookies.txt");
	return TRUE;
}

static BOOL past(const FILETIME *time)
{
	FILETIME now;
	GetSystemTimeAsFileTime(&now);
	return CompareFileTime(time, &now) <= 0;
}

static void insert(struct cookie *cookie)
{
	struct cookie **at = &cookies;
	while (*at) {
		struct cookie *const old = *at;
		if (!lstrcmpiW(old->domain, cookie->domain) && !lstrcmpW(old->path, cookie->path) && !lstrcmpW(old->name, cookie->name)) {
			*at = old->next;
			drop(old);
		} else {
			at = &old->next;
		}
	}
	/* Longer paths go first, and cookies of the same length in the order they came. */
	for (at = &cookies; *at && lstrlenW((*at)->path) >= lstrlenW(cookie->path); at = &(*at)->next)
		;
	cookie->next = *at;
	*at = cookie;
}

/* One field of a line of the file, which ends with a tab or with the line. */
static WCHAR *field(const WCHAR **at)
{
	const WCHAR *start = *at, *end = start;
	while (*end && *end != L'\t' && *end != L'\n')
		++end;
	*at = *end == L'\t' ? end + 1 : end;
	return copy_part(start, end - start);
}

static void load(void)
{
	WCHAR file[MAX_PATH + 64], *text;
	WIN32_FILE_ATTRIBUTE_DATA data;
	const WCHAR *at;
	HANDLE handle;
	DWORD got = 0;
	if (!store_file(file) || !GetFileAttributesExW(file, GetFileExInfoStandard, &data) || !CompareFileTime(&data.ftLastWriteTime, &read_at))
		return;
	handle = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
	if (handle == INVALID_HANDLE_VALUE)
		return;
	text = take(data.nFileSizeLow + sizeof(WCHAR));
	if (text)
		ReadFile(handle, text, data.nFileSizeLow, &got, NULL);
	CloseHandle(handle);
	read_at = data.ftLastWriteTime;
	/* The file has all the lasting ones, also those another process took away. */
	for (struct cookie **place = &cookies; *place;) {
		struct cookie *const old = *place;
		if (old->lasting) {
			*place = old->next;
			drop(old);
		} else {
			place = &old->next;
		}
	}
	for (at = text; at && *at; at += *at == L'\n') {
		struct cookie *cookie = take(sizeof *cookie);
		WCHAR *flags, *expires;
		ULARGE_INTEGER time;
		if (!cookie)
			break;
		cookie->domain = field(&at);
		cookie->path = field(&at);
		flags = field(&at);
		expires = field(&at);
		cookie->name = field(&at);
		cookie->value = field(&at);
		while (*at && *at != L'\n')
			++at;
		cookie->lasting = TRUE;
		cookie->secure = flags && find_character(flags, L's') != NULL;
		cookie->hidden = flags && find_character(flags, L'h') != NULL;
		cookie->host_only = flags && find_character(flags, L'o') != NULL;
		time.QuadPart = expires ? read_number(expires) : 0;
		cookie->expires.dwLowDateTime = time.LowPart;
		cookie->expires.dwHighDateTime = time.HighPart;
		give_back(flags);
		give_back(expires);
		if (cookie->value && cookie->domain[0] && !past(&cookie->expires))
			insert(cookie);
		else
			drop(cookie);
	}
	give_back(text);
}

static void save(void)
{
	WCHAR file[MAX_PATH + 64];
	WIN32_FILE_ATTRIBUTE_DATA data;
	struct text text = {0};
	HANDLE handle;
	DWORD put;
	if (!store_file(file))
		return;
	for (const struct cookie *cookie = cookies; cookie; cookie = cookie->next) {
		const ULARGE_INTEGER time = {{cookie->expires.dwLowDateTime, cookie->expires.dwHighDateTime}};
		if (!cookie->lasting || past(&cookie->expires))
			continue;
		add_text(&text, cookie->domain);
		add_text(&text, L"\t");
		add_text(&text, cookie->path);
		add_text(&text, L"\t-");
		add_text(&text, cookie->secure ? L"s" : L"");
		add_text(&text, cookie->hidden ? L"h" : L"");
		add_text(&text, cookie->host_only ? L"o" : L"");
		add_text(&text, L"\t");
		add_number(&text, time.QuadPart);
		add_text(&text, L"\t");
		add_text(&text, cookie->name);
		add_text(&text, L"\t");
		add_text(&text, cookie->value);
		add_text(&text, L"\n");
	}
	handle = CreateFileW(file, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (handle != INVALID_HANDLE_VALUE) {
		WriteFile(handle, text.data, (DWORD)(text.length * sizeof(WCHAR)), &put, NULL);
		CloseHandle(handle);
		if (GetFileAttributesExW(file, GetFileExInfoStandard, &data))
			read_at = data.ftLastWriteTime;
	}
	give_back(text.data);
}

/* ---- setting ---- */

static BOOL in_domain(const WCHAR *host, const WCHAR *domain)
{
	const int whole = lstrlenW(host), part = lstrlenW(domain);
	return whole >= part && !lstrcmpiW(host + whole - part, domain) && (whole == part || host[whole - part - 1] == L'.');
}

/* The value of an attribute of a cookie, or null when the piece is not that attribute. */
static const WCHAR *attribute(const WCHAR *piece, const WCHAR *name)
{
	const int length = lstrlenW(name);
	if (!starts_with(piece, name) || (piece[length] && piece[length] != L'='))
		return NULL;
	return piece + length + (piece[length] == L'=');
}

static WCHAR *trimmed(const WCHAR *start, const WCHAR *end)
{
	while (start < end && (*start == L' ' || *start == L'\t'))
		++start;
	while (end > start && (end[-1] == L' ' || end[-1] == L'\t'))
		--end;
	return copy_part(start, end - start);
}

/* Keeps a cookie as a Set-Cookie header or a program writes it, for a page at the given host and path. */
static BOOL set_cookie(const WCHAR *host, const WCHAR *path, const WCHAR *line, DWORD flags)
{
	struct cookie *cookie = take(sizeof *cookie);
	const WCHAR *end = line, *equals;
	const WCHAR *last = path;
	BOOL kept = TRUE;
	HANDLE mutex;
	if (!cookie)
		return FALSE;
	while (*end && *end != L';')
		++end;
	for (equals = line; equals < end && *equals != L'='; ++equals)
		;
	cookie->name = equals < end ? trimmed(line, equals) : copy_text(L"");
	cookie->value = trimmed(equals < end ? equals + 1 : line, end);
	cookie->domain = copy_text(host);
	cookie->host_only = TRUE;
	for (const WCHAR *at = path; *at; ++at)
		if (*at == L'/')
			last = at;
	cookie->path = copy_part(path, last == path ? 1 : last - path);
	while (*end) {
		const WCHAR *start = end + 1, *value;
		WCHAR *piece;
		for (end = start; *end && *end != L';'; ++end)
			;
		piece = trimmed(start, end);
		if (!piece)
			break;
		if ((value = attribute(piece, L"domain")) && value[0]) {
			value += *value == L'.';
			/* A site speaks for itself and the domain it is in, not for a whole top level domain. */
			if (!in_domain(host, value) || (!find_character(value, L'.') && lstrcmpiW(host, value)))
				kept = FALSE;
			give_back(cookie->domain);
			cookie->domain = copy_text(value);
			cookie->host_only = FALSE;
		} else if ((value = attribute(piece, L"path")) && value[0] == L'/') {
			give_back(cookie->path);
			cookie->path = copy_text(value);
		} else if ((value = attribute(piece, L"expires")) && !cookie->lasting) {
			cookie->lasting = parse_time(value, &cookie->expires);
		} else if ((value = attribute(piece, L"max-age"))) {
			ULARGE_INTEGER time;
			GetSystemTimeAsFileTime(&cookie->expires);
			time.LowPart = cookie->expires.dwLowDateTime;
			time.HighPart = cookie->expires.dwHighDateTime;
			time.QuadPart = *value == L'-' ? 0 : time.QuadPart + read_number(value) * 10000000;
			cookie->expires.dwLowDateTime = time.LowPart;
			cookie->expires.dwHighDateTime = time.HighPart;
			cookie->lasting = TRUE;
		} else if (attribute(piece, L"secure")) {
			cookie->secure = TRUE;
		} else if (attribute(piece, L"httponly")) {
			/* Such a cookie is for servers; a program sets it only when it says it means to. */
			cookie->hidden = TRUE;
			kept = kept && (flags & INTERNET_COOKIE_HTTPONLY);
		}
		give_back(piece);
	}
	if (!kept) {
		drop(cookie);
		return fail(ERROR_INVALID_OPERATION);
	}
	mutex = CreateMutexW(NULL, FALSE, L"Local\\RavenInternetCookies");
	if (mutex)
		WaitForSingleObject(mutex, 5000);
	AcquireSRWLockExclusive(&lock);
	load();
	insert(cookie);
	/* A cookie that has ended takes the place of the one it ends, and goes. */
	save();
	if (cookie->lasting && past(&cookie->expires))
		for (struct cookie **at = &cookies; *at; at = &(*at)->next)
			if (*at == cookie) {
				*at = cookie->next;
				drop(cookie);
				break;
			}
	ReleaseSRWLockExclusive(&lock);
	if (mutex) {
		ReleaseMutex(mutex);
		CloseHandle(mutex);
	}
	return TRUE;
}

void keep_cookie(const WCHAR *host, const WCHAR *path, const WCHAR *line, DWORD flags)
{
	set_cookie(host, path, line, flags);
}

/* Lets go of the cookies that last as long as the browser does. */
void end_cookie_session(void)
{
	AcquireSRWLockExclusive(&lock);
	for (struct cookie **at = &cookies; *at;) {
		struct cookie *const cookie = *at;
		if (cookie->lasting) {
			at = &cookie->next;
		} else {
			*at = cookie->next;
			drop(cookie);
		}
	}
	ReleaseSRWLockExclusive(&lock);
}

/* ---- asking ---- */

static BOOL in_path(const WCHAR *path, const WCHAR *start)
{
	const int length = lstrlenW(start);
	if (lstrlenW(path) < length || CompareStringOrdinal(path, length, start, length, FALSE) != CSTR_EQUAL)
		return FALSE;
	return !path[length] || path[length] == L'/' || start[length - 1] == L'/';
}

/* The cookies a page is sent, as in a Cookie header, or null when it has none. */
WCHAR *cookies_for(const WCHAR *host, const WCHAR *path, BOOL secure, BOOL hidden, const WCHAR *name)
{
	struct text text = {0};
	AcquireSRWLockExclusive(&lock);
	load();
	for (const struct cookie *cookie = cookies; cookie; cookie = cookie->next) {
		if (cookie->host_only ? lstrcmpiW(host, cookie->domain) : !in_domain(host, cookie->domain))
			continue;
		if (!in_path(path, cookie->path) || (cookie->secure && !secure) || (cookie->hidden && !hidden) || (cookie->lasting && past(&cookie->expires)) ||
			(name && lstrcmpiW(name, cookie->name)))
			continue;
		if (text.length)
			add_text(&text, L"; ");
		if (cookie->name[0]) {
			add_text(&text, cookie->name);
			add_text(&text, L"=");
		}
		add_text(&text, cookie->value);
	}
	ReleaseSRWLockExclusive(&lock);
	return text.data;
}

/* ---- the functions ---- */

DWORD WINAPI InternetSetCookieExW(LPCWSTR address, LPCWSTR name, LPCWSTR data, DWORD flags, DWORD_PTR reserved)
{
	struct text line = {0};
	struct url url;
	DWORD error;
	BOOL kept;
	if (!address || !data)
		return fail(ERROR_INVALID_PARAMETER);
	error = split_url(address, &url);
	if (error)
		return fail(error);
	if (name && name[0]) {
		add_text(&line, name);
		add_text(&line, L"=");
	}
	add_text(&line, data);
	if (find_character(url.path, L'?'))
		*(WCHAR *)find_character(url.path, L'?') = 0;
	kept = set_cookie(url.host, url.path, line.data, flags);
	error = GetLastError();
	give_back(line.data);
	clear_url(&url);
	SetLastError(error);
	return kept ? COOKIE_STATE_ACCEPT : COOKIE_STATE_UNKNOWN;
}

DWORD WINAPI InternetSetCookieExA(LPCSTR address, LPCSTR name, LPCSTR data, DWORD flags, DWORD_PTR reserved)
{
	WCHAR *wide_address = widen(address), *wide_name = widen(name), *wide_data = widen(data);
	const DWORD state = InternetSetCookieExW(wide_address, wide_name, wide_data, flags, reserved);
	give_back(wide_address);
	give_back(wide_name);
	give_back(wide_data);
	return state;
}

BOOL WINAPI InternetSetCookieW(LPCWSTR url, LPCWSTR name, LPCWSTR data) { return InternetSetCookieExW(url, name, data, 0, 0) == COOKIE_STATE_ACCEPT; }
BOOL WINAPI InternetSetCookieA(LPCSTR url, LPCSTR name, LPCSTR data) { return InternetSetCookieExA(url, name, data, 0, 0) == COOKIE_STATE_ACCEPT; }

/* The size is counted with the final zero: in characters for a text handed out, in bytes for the room that is needed. */
static BOOL get_cookies(const WCHAR *address, const WCHAR *name, void *buffer, DWORD *size, DWORD flags, BOOL wide)
{
	const DWORD unit = wide ? sizeof(WCHAR) : 1;
	WCHAR *text = NULL;
	struct url url;
	DWORD error, length;
	if (!address || !size)
		return fail(ERROR_INVALID_PARAMETER);
	error = split_url(address, &url);
	if (error)
		return fail(error);
	if (find_character(url.path, L'?'))
		*(WCHAR *)find_character(url.path, L'?') = 0;
	text = cookies_for(url.host, url.path, url.scheme == INTERNET_SCHEME_HTTPS, (flags & INTERNET_COOKIE_HTTPONLY) != 0, name && name[0] ? name : NULL);
	clear_url(&url);
	if (!text)
		return fail(ERROR_NO_MORE_ITEMS);
	length = wide ? lstrlenW(text) + 1 : WideCharToMultiByte(CP_ACP, 0, text, -1, NULL, 0, NULL, NULL);
	if (!buffer || *size < length) {
		*size = length * unit;
		give_back(text);
		return buffer ? fail(ERROR_INSUFFICIENT_BUFFER) : TRUE;
	}
	if (wide)
		memcpy(buffer, text, length * sizeof(WCHAR));
	else
		WideCharToMultiByte(CP_ACP, 0, text, -1, buffer, length, NULL, NULL);
	*size = length;
	give_back(text);
	return TRUE;
}

BOOL WINAPI InternetGetCookieExW(LPCWSTR url, LPCWSTR name, LPWSTR buffer, DWORD *size, DWORD flags, LPVOID reserved)
{
	return get_cookies(url, name, buffer, size, flags, TRUE);
}

BOOL WINAPI InternetGetCookieExA(LPCSTR url, LPCSTR name, LPSTR buffer, DWORD *size, DWORD flags, LPVOID reserved)
{
	WCHAR *wide_url = widen(url), *wide_name = widen(name);
	const BOOL result = get_cookies(wide_url, wide_name, buffer, size, flags, FALSE);
	const DWORD error = GetLastError();
	give_back(wide_url);
	give_back(wide_name);
	SetLastError(error);
	return result;
}

BOOL WINAPI InternetGetCookieW(LPCWSTR url, LPCWSTR name, LPWSTR buffer, DWORD *size) { return InternetGetCookieExW(url, NULL, buffer, size, 0, NULL); }
BOOL WINAPI InternetGetCookieA(LPCSTR url, LPCSTR name, LPSTR buffer, DWORD *size) { return InternetGetCookieExA(url, NULL, buffer, size, 0, NULL); }
