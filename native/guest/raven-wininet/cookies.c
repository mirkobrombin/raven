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
