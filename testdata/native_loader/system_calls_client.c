/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Calls of the system few programs make: mailslots, the names and streams of a file, what the native API says of objects, transfers of
 * scattered pages, files sent over sockets, names of a directory service, accounts, and how a symbol server files a program. */
#include <winsock2.h>
#include <mswsock.h>
#include <windows.h>
#include <winternl.h>
#include <ntdsapi.h>

#define CHECK(condition) do { ++checks; if (!(condition)) return __LINE__; } while (0)

static int checks;
static WCHAR folder[MAX_PATH];

static const WCHAR *in_folder(WCHAR *path, const WCHAR *name)
{
	lstrcpyW(path, folder);
	lstrcatW(path, name);
	return path;
}

static BOOL write_file(const WCHAR *path, const void *bytes, DWORD size)
{
	const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	DWORD done = 0;
	WriteFile(file, bytes, size, &done, NULL);
	return CloseHandle(file) && done == size;
}

static int check_mailslots(void)
{
	static const WCHAR name[] = L"\\\\.\\mailslot\\raven\\letters";
	const HANDLE slot = CreateMailslotW(name, 0, 0, NULL);
	DWORD next, count, done;
	char text[16];
	CHECK(slot != INVALID_HANDLE_VALUE);
	CHECK(GetMailslotInfo(slot, NULL, &next, &count, NULL) && next == MAILSLOT_NO_MESSAGE && !count);
	const HANDLE sender = CreateFileW(name, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	CHECK(sender != INVALID_HANDLE_VALUE);
	CHECK(WriteFile(sender, "one", 3, &done, NULL) && done == 3);
	CHECK(WriteFile(sender, "three", 5, &done, NULL) && done == 5);
	CHECK(GetMailslotInfo(slot, NULL, &next, &count, NULL) && next == 3 && count == 2);
	CHECK(ReadFile(slot, text, sizeof text, &done, NULL) && done == 3 && text[0] == 'o');
	CHECK(!ReadFile(slot, text, 2, &done, NULL) && GetLastError() == ERROR_INSUFFICIENT_BUFFER);
	CHECK(ReadFile(slot, text, sizeof text, &done, NULL) && done == 5 && text[0] == 't');
	CHECK(!ReadFile(slot, text, sizeof text, &done, NULL) && GetLastError() == ERROR_SEM_TIMEOUT);
	CloseHandle(sender);
	CHECK(CloseHandle(slot));
	CHECK(CreateFileW(name, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL) == INVALID_HANDLE_VALUE);
	return 0;
}

static int check_names(void)
{
	WCHAR first[MAX_PATH], second[MAX_PATH], name[MAX_PATH];
	WIN32_FIND_STREAM_DATA stream;
	DWORD size = MAX_PATH;
	HANDLE search;
	int names = 1;
	CHECK(write_file(in_folder(first, L"names-one.txt"), "hello", 5));
	DeleteFileW(in_folder(second, L"names-two.txt"));
	CHECK(CreateHardLinkW(second, first, NULL));
	search = FindFirstFileNameW(first, 0, &size, name);
	CHECK(search != INVALID_HANDLE_VALUE && name[0] == '\\');
	while (size = MAX_PATH, FindNextFileNameW(search, &size, name))
		++names;
	CHECK(GetLastError() == ERROR_HANDLE_EOF && names == 2);
	CHECK(FindClose(search));
	search = FindFirstStreamW(first, FindStreamInfoStandard, &stream, 0);
	CHECK(search != INVALID_HANDLE_VALUE && !lstrcmpW(stream.cStreamName, L"::$DATA") && stream.StreamSize.QuadPart == 5);
	CHECK(!FindNextStreamW(search, &stream) && GetLastError() == ERROR_HANDLE_EOF);
	CHECK(FindClose(search));
	CHECK(DeleteFileW(first) && DeleteFileW(second));
	return 0;
}

typedef LONG (NTAPI *query_object)(HANDLE, ULONG, void *, ULONG, ULONG *);
