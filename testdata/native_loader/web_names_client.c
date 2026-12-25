/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Addresses put together and dates read and written by WinHTTP, and the names, domains and passwords the security calls keep in one. */
#include <windows.h>
#include <winhttp.h>
#define SECURITY_WIN32
#include <sspi.h>
#include "measured_lines.h"
#include "web_names_answers.inc"

static void addresses(void)
{
	static WCHAR http[] = L"http", https[] = L"https", ftp[] = L"ftp", host[] = L"www.example.org", user[] = L"me", secret[] = L"pass word", path[] = L"/a b/c%d", bare[] = L"file.html",
		extra[] = L"?q=a b&\x00e9=1", empty[] = L"", all[] = L"xhost:yy";
	struct {
		WCHAR *scheme;
		int number;
		WCHAR *host;
		int port;
		WCHAR *user, *password, *path, *extra;
	} static const cases[] = {{http, 0, host, 80, NULL, NULL, path, extra}, {NULL, INTERNET_SCHEME_HTTPS, host, 443, NULL, NULL, path, NULL}, {NULL, INTERNET_SCHEME_HTTP, host, 443, NULL, NULL, NULL, NULL},
		{https, 0, host, 8080, user, secret, path, extra}, {http, 0, host, 0, user, NULL, bare, NULL}, {http, 0, host, 80, NULL, secret, path, NULL}, {ftp, 0, host, 21, NULL, NULL, path, NULL},
		{http, 0, NULL, 80, NULL, NULL, path, NULL}, {NULL, 0, host, 80, NULL, NULL, path, NULL}, {http, INTERNET_SCHEME_HTTPS, host, 80, NULL, NULL, empty, NULL}, {all, 0, host, 80, NULL, NULL, NULL, extra}};
	for (int index = 0; index < (int)ARRAYSIZE(cases); ++index)
		for (int escape = 0; escape < 2; ++escape) {
			URL_COMPONENTS parts = {.dwStructSize = sizeof parts};
			WCHAR out[256] = L"";
			DWORD length = 256;
			parts.lpszScheme = cases[index].scheme;
			parts.nScheme = cases[index].number;
			parts.lpszHostName = cases[index].host;
			parts.nPort = (INTERNET_PORT)cases[index].port;
			parts.lpszUserName = cases[index].user;
			parts.lpszPassword = cases[index].password;
			parts.lpszUrlPath = cases[index].path;
			parts.lpszExtraInfo = cases[index].extra;
			parts.dwSchemeLength = cases[index].scheme ? (DWORD)lstrlenW(cases[index].scheme) : 0;
			parts.dwHostNameLength = cases[index].host ? (DWORD)lstrlenW(cases[index].host) : 0;
			parts.dwUserNameLength = cases[index].user ? (DWORD)lstrlenW(cases[index].user) : 0;
			parts.dwPasswordLength = cases[index].password ? (DWORD)lstrlenW(cases[index].password) : 0;
			parts.dwUrlPathLength = cases[index].path ? (DWORD)lstrlenW(cases[index].path) : 0;
			parts.dwExtraInfoLength = cases[index].extra ? (DWORD)lstrlenW(cases[index].extra) : 0;
			SetLastError(0);
			const BOOL done = WinHttpCreateUrl(&parts, escape ? ICU_ESCAPE : 0, out, &length);
			note("address %d %d: %d %u", index, escape, done, done ? 0 : GetLastError());
			note(" %u [%S]\n", length, out);
			if (index || escape)
				continue;
			length = 5;
			SetLastError(0);
			note("small %d", WinHttpCreateUrl(&parts, 0, out, &length));
			note(" %u %u", GetLastError(), length);
			length = 256;
			SetLastError(0);
			note(" no room %d", WinHttpCreateUrl(&parts, 0, NULL, &length));
			note(" %u %u", GetLastError(), length);
			parts.dwStructSize = 4;
			SetLastError(0);
			note(" wrong %d", WinHttpCreateUrl(&parts, 0, out, &length));
			note(" %u\n", GetLastError());
		}
}

static void dates(void)
{
	static const WCHAR *const texts[] = {L"Mon, 07 Dec 2026 08:09:10 GMT", L"mon, 7 dec 2026 8:9:10", L"Monday, 07-Dec-26 08:09:10 GMT", L"Mon Dec  7 08:09:10 2026", L"7 Dec 2026", L"nothing",
		L"", L"Tue, 07 Dec 2026 08:09:10 GMT", L"Mon, 07 Dec 2026"};
	const SYSTEMTIME time = {2026, 12, 1, 7, 8, 9, 10, 500}, wrong = {2026, 13, 1, 7, 8, 9, 10, 0};
	WCHAR text[WINHTTP_TIME_FORMAT_BUFSIZE / sizeof(WCHAR) + 1] = L"";
	note("date %d", WinHttpTimeFromSystemTime(&time, text));
	note(" [%S]", text);
	SetLastError(0);
	note(" wrong %d", WinHttpTimeFromSystemTime(&wrong, text));
	note(" %u\n", GetLastError());
	for (int index = 0; index < (int)ARRAYSIZE(texts); ++index) {
		/* What a text leaves out may be taken from today, so only the parts it has are told. */
		SYSTEMTIME read = {0};
		SetLastError(0);
		const BOOL done = WinHttpTimeToSystemTime(texts[index], &read);
		note("time %d: %d %u", index, done, done ? 0 : GetLastError());
		if (index != 5 && index != 6)
			note(" %d-%d-%d", read.wYear, read.wMonth, read.wDay);
		if (index < 4 || index == 7)
			note(" %d:%d:%d %d", read.wHour, read.wMinute, read.wSecond, read.wDayOfWeek);
		note("\n");
	}
	note("platform %d\n", WinHttpCheckPlatform());
}

static void identities(void)
{
	const HMODULE library = LoadLibraryW(L"secur32.dll");
	SECURITY_STATUS (WINAPI *const encode)(PCWSTR, PCWSTR, PCWSTR, void **) = (void *)GetProcAddress(library, "SspiEncodeStringsAsAuthIdentity");
	SECURITY_STATUS (WINAPI *const decode)(void *, PCWSTR *, PCWSTR *, PCWSTR *) = (void *)GetProcAddress(library, "SspiEncodeAuthIdentityAsStrings");
	void (WINAPI *const release)(void *) = (void *)GetProcAddress(library, "SspiFreeAuthIdentity");
	void (WINAPI *const local)(void *) = (void *)GetProcAddress(library, "SspiLocalFree");
	void (WINAPI *const zero)(void *) = (void *)GetProcAddress(library, "SspiZeroAuthIdentity");
	static const WCHAR *const cases[][3] = {{L"me", L"place", L"secret"}, {L"me", NULL, L"secret"}, {L"place\\me", NULL, L"secret"}, {L"me@place", NULL, L"secret"}, {NULL, NULL, L"secret"}, {L"me", L"place", NULL},
		{NULL, NULL, NULL}, {L"", L"", L""}};
	if (!encode || !decode || !release || !local) {
		note("no identities\n");
		return;
	}
	for (int index = 0; index < (int)ARRAYSIZE(cases); ++index) {
		void *identity = NULL;
		const WCHAR *user = NULL, *domain = NULL, *password = NULL;
		note("identity %d: %x", index, encode(cases[index][0], cases[index][1], cases[index][2], &identity));
		note(" %d", identity != NULL);
		if (identity) {
			note(" %x", decode(identity, &user, &domain, &password));
			note(" [%S]", user ? user : L"none");
			note(" [%S]", domain ? domain : L"none");
			note(" [%S]", password ? password : L"none");
			if (user)
				local((void *)user);
			if (domain)
				local((void *)domain);
			if (password)
				local((void *)password);
			release(identity);
		}
		note("\n");
	}
	if (zero) {
		void *identity = NULL;
		const WCHAR *user = NULL, *domain = NULL, *password = NULL;
		encode(L"me", L"place", L"secret", &identity);
		zero(identity);
		note("emptied %x", decode(identity, &user, &domain, &password));
		note(" [%S]", user ? user : L"none");
		note(" [%S]\n", password ? password : L"none");
		zero(NULL);
		release(identity);
		release(NULL);
	}
}

int raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	addresses();
	dates();
	identities();
	measured_end();
	return 0;
}
