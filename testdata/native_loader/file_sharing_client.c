/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What one handle to a file keeps others from: every access with every sharing beside every other, then deleting, moving, copying and emptying a file
 * that is open, handles that are copies, locks on all of a file, and another process. */
#include <windows.h>
#ifndef SHOW_LINES
#include "file_sharing_answers.inc"
#endif
#include "measured_lines.h"

static WCHAR folder[MAX_PATH], path[MAX_PATH + 20], other[MAX_PATH + 20];

static HANDLE open_as(const WCHAR *name, DWORD access, DWORD share, DWORD how, DWORD flags)
{
	SetLastError(0);
	return CreateFileW(name, access, share, NULL, how, flags, NULL);
}

/* The error of a try, and nothing left open. */
static DWORD try_open(const WCHAR *name, DWORD access, DWORD share, DWORD how)
{
	const HANDLE file = open_as(name, access, share, how, 0);
	const DWORD error = GetLastError();
	if (file != INVALID_HANDLE_VALUE)
		CloseHandle(file);
	return error;
}

static void fill(const WCHAR *name)
{
	DWORD done;
	const HANDLE file = open_as(name, GENERIC_WRITE, 0, CREATE_ALWAYS, 0);
	WriteFile(file, "content", 7, &done, NULL);
	CloseHandle(file);
}

static DWORD size_of(const WCHAR *name)
{
	WIN32_FILE_ATTRIBUTE_DATA about = {0};
	return GetFileAttributesExW(name, GetFileExInfoStandard, &about) ? about.nFileSizeLow : 77;
}

static const DWORD accesses[] = {0, FILE_READ_ATTRIBUTES, FILE_WRITE_ATTRIBUTES, GENERIC_READ, GENERIC_WRITE, GENERIC_READ | GENERIC_WRITE, DELETE, FILE_READ_DATA, FILE_APPEND_DATA, GENERIC_EXECUTE, GENERIC_ALL};

static void show_pairs(void)
{
	for (int first = 0; first < (int)ARRAYSIZE(accesses); ++first)
		for (DWORD share = 0; share < 8; ++share) {
			const HANDLE file = open_as(path, accesses[first], share, OPEN_EXISTING, 0);
			note("%08lx/%lu:", accesses[first], share);
			for (int second = 0; second < (int)ARRAYSIZE(accesses); ++second) {
				note(" ");
				for (DWORD allowed = 0; allowed < 8; ++allowed)
					note("%s", try_open(path, accesses[second], allowed, OPEN_EXISTING) == ERROR_SHARING_VIOLATION ? "-" : "+");
			}
			note("\n");
			CloseHandle(file);
		}
}

static void show_changes(void)
{
	for (DWORD share = 0; share < 8; ++share) {
		BOOL good;
		fill(path);
		DeleteFileW(other);
		HANDLE file = open_as(path, GENERIC_READ, share, OPEN_EXISTING, 0);
		note("shared %lu:", share);
		SetLastError(0);
		good = CopyFileW(path, other, FALSE);
		note(" copy %d", good);
		note(" %lu", GetLastError());
		SetLastError(0);
		good = CopyFileW(other, path, FALSE);
		note(" onto %d", good);
		note(" %lu", GetLastError());
		note(" emptied %lu", try_open(path, GENERIC_WRITE, 7, TRUNCATE_EXISTING));
		note(" %lu", size_of(path));
		note(" anew %lu", try_open(path, GENERIC_WRITE, 7, CREATE_ALWAYS));
		note(" %lu", size_of(path));
		DeleteFileW(other);
		SetLastError(0);
		good = MoveFileW(path, other);
		note(" moved %d", good);
		note(" %lu", GetLastError());
		if (good)
			MoveFileW(other, path);
		SetLastError(0);
		good = SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
		note(" attributes %d", good);
		SetLastError(0);
		good = DeleteFileW(path);
		note(" deleted %d", good);
		note(" %lu", GetLastError());
		note("\n");
		CloseHandle(file);
		note("after %d\n", GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES);
	}
	fill(path);
}

static void show_copies(void)
{
	HANDLE file = open_as(path, GENERIC_READ | GENERIC_WRITE, 0, OPEN_EXISTING, 0), copy = NULL;
	OVERLAPPED place = {0};
	DuplicateHandle(GetCurrentProcess(), file, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS);
	CloseHandle(file);
	note("held by a copy %lu\n", try_open(path, GENERIC_READ, 7, OPEN_EXISTING));
	CloseHandle(copy);
	note("let go %lu\n", try_open(path, GENERIC_READ, 7, OPEN_EXISTING));
	/* A lock on all of the file, and its end, leave the sharing as it is. */
	file = open_as(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, OPEN_EXISTING, 0);
	BOOL good = LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, MAXDWORD, MAXDWORD, &place);
	note("lock %d", good);
	note(" read %lu", try_open(path, GENERIC_READ, 7, OPEN_EXISTING));
	note(" write %lu", try_open(path, GENERIC_WRITE, 7, OPEN_EXISTING));
	good = UnlockFileEx(file, 0, MAXDWORD, MAXDWORD, &place);
	note(" unlock %d", good);
	note(" read %lu", try_open(path, GENERIC_READ, 7, OPEN_EXISTING));
	note(" write %lu\n", try_open(path, GENERIC_WRITE, 7, OPEN_EXISTING));
	SetLastError(0);
	copy = ReOpenFile(file, GENERIC_READ, FILE_SHARE_READ, 0);
	note("again %d", copy != INVALID_HANDLE_VALUE);
	note(" %lu", GetLastError());
	SetLastError(0);
	copy = ReOpenFile(file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0);
	note(" sharing more %d", copy != INVALID_HANDLE_VALUE);
	note(" %lu\n", GetLastError());
	CloseHandle(copy);
	CloseHandle(file);
	/* A file that goes with its handle. */
	file = open_as(path, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, FILE_FLAG_DELETE_ON_CLOSE);
	note("goes when closed: read %lu", try_open(path, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING));
	note(" sharing that %lu", try_open(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, OPEN_EXISTING));
	CloseHandle(file);
	note(" then %d\n", GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES);
	fill(path);
}

/* The other process: it tries what the first has open, and says so by its end. */
static void show_process(void)
{
	WCHAR line[2 * MAX_PATH + 20], self[MAX_PATH];
	STARTUPINFOW startup = {sizeof startup};
	PROCESS_INFORMATION process;
	DWORD code = 0;
	GetModuleFileNameW(NULL, self, ARRAYSIZE(self));
	for (int shared = 0; shared < 2; ++shared) {
		const HANDLE file = open_as(path, GENERIC_READ | GENERIC_WRITE, shared ? 7 : 0, OPEN_EXISTING, 0);
		wsprintfW(line, L"\"%s\" /other", self);
		if (!CreateProcessW(self, line, NULL, NULL, FALSE, 0, NULL, folder, &startup, &process)) {
			note("no process %lu\n", GetLastError());
			return;
		}
		WaitForSingleObject(process.hProcess, 20000);
		GetExitCodeProcess(process.hProcess, &code);
		CloseHandle(process.hThread);
		CloseHandle(process.hProcess);
		CloseHandle(file);
		note("from another process %lu\n", code);
	}
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	GetTempPathW(MAX_PATH - 20, folder);
	const WCHAR *const command = GetCommandLineW();
	const int length = lstrlenW(command);
	if (length > 6 && !lstrcmpW(command + length - 6, L"/other")) {
		wsprintfW(path, L"%ssharing-test.txt", folder);
		ExitProcess(1000 + try_open(path, GENERIC_READ, 7, OPEN_EXISTING));
	}
	wsprintfW(path, L"%ssharing-test.txt", folder);
	wsprintfW(other, L"%ssharing-other.txt", folder);
	fill(path);
	show_pairs();
	show_changes();
	show_copies();
	show_process();
	DeleteFileW(path);
	DeleteFileW(other);
	measured_end();
}
