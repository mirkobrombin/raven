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

static int check_native(void)
{
	const HMODULE native = GetModuleHandleW(L"ntdll.dll");
	const query_object semaphore = (query_object)GetProcAddress(native, "NtQuerySemaphore"), mutant = (query_object)GetProcAddress(native, "NtQueryMutant"),
		timer = (query_object)GetProcAddress(native, "ZwQueryTimer"), port = (query_object)GetProcAddress(native, "NtQueryIoCompletion");
	struct { LONG count; BOOLEAN mine, abandoned; } held;
	struct { LONGLONG left; BOOLEAN signaled; } due;
	LARGE_INTEGER when;
	LONG two[2];
	ULONG needed;
	CHECK(semaphore && mutant && timer && port);
	const HANDLE counted = CreateSemaphoreW(NULL, 2, 5, NULL), lock = CreateMutexW(NULL, FALSE, NULL), alarm = CreateWaitableTimerW(NULL, TRUE, NULL),
		queue = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);
	CHECK(!semaphore(counted, 0, two, sizeof two, &needed) && two[0] == 2 && two[1] == 5 && needed == sizeof two);
	CHECK(semaphore(counted, 0, two, 4, NULL) == (LONG)0xc0000004 && semaphore(lock, 0, two, sizeof two, NULL) == (LONG)0xc0000024);
	CHECK(!mutant(lock, 0, &held, sizeof held, NULL) && held.count == 1 && !held.mine && !held.abandoned);
	WaitForSingleObject(lock, INFINITE);
	WaitForSingleObject(lock, INFINITE);
	CHECK(!mutant(lock, 0, &held, sizeof held, NULL) && held.count == -1 && held.mine);
	ReleaseMutex(lock);
	ReleaseMutex(lock);
	CHECK(!mutant(lock, 0, &held, sizeof held, NULL) && held.count == 1 && !held.mine);
	when.QuadPart = -600000000;
	CHECK(SetWaitableTimer(alarm, &when, 0, NULL, NULL, FALSE));
	CHECK(!timer(alarm, 0, &due, sizeof due, NULL) && due.left > 500000000 && due.left <= 600000000 && !due.signaled);
	CHECK(PostQueuedCompletionStatus(queue, 1, 2, NULL) && !port(queue, 0, two, sizeof(LONG), NULL) && two[0] == 1);
	CloseHandle(counted);
	CloseHandle(lock);
	CloseHandle(alarm);
	CloseHandle(queue);
	return 0;
}

static int check_scatter(void)
{
	WCHAR path[MAX_PATH];
	FILE_SEGMENT_ELEMENT pieces[3] = {{0}};
	OVERLAPPED about = {0};
	DWORD done;
	BYTE *const pages = VirtualAlloc(NULL, 4 * 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
	const HANDLE file = CreateFileW(in_folder(path, L"scatter.bin"), GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
		FILE_FLAG_OVERLAPPED | FILE_FLAG_NO_BUFFERING | FILE_FLAG_DELETE_ON_CLOSE, NULL);
	CHECK(file != INVALID_HANDLE_VALUE);
	pages[0] = 1;
	pages[2 * 4096] = 2;
	/* The last page of the memory goes first. */
	pieces[0].Buffer = PtrToPtr64(pages + 2 * 4096);
	pieces[1].Buffer = PtrToPtr64(pages);
	CHECK(WriteFileGather(file, pieces, 2 * 4096, NULL, &about) || GetLastError() == ERROR_IO_PENDING);
	CHECK(GetOverlappedResult(file, &about, &done, TRUE) && done == 2 * 4096);
	pieces[0].Buffer = PtrToPtr64(pages + 4096);
	pieces[1].Buffer = PtrToPtr64(pages + 3 * 4096);
	CHECK(ReadFileScatter(file, pieces, 2 * 4096, NULL, &about) || GetLastError() == ERROR_IO_PENDING);
	CHECK(GetOverlappedResult(file, &about, &done, TRUE) && done == 2 * 4096 && pages[4096] == 2 && pages[3 * 4096] == 1);
	CloseHandle(file);
	VirtualFree(pages, 0, MEM_RELEASE);
	return 0;
}

static DWORD receive_whole(SOCKET from, char *text, DWORD room)
{
	DWORD have = 0;
	int got;
	while (have < room && (got = recv(from, text + have, (int)(room - have), 0)) > 0)
		have += (DWORD)got;
	return have;
}

static BOOL same(const char *left, const char *right, DWORD size)
{
	while (size && *left == *right)
		++left, ++right, --size;
	return !size;
}
