/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven multimedia thread component: avrt.dll, the interface programs take a multimedia thread through.
 *
 * Nothing here schedules threads: the scheduler is a Windows service with no counterpart in this runtime, and a program that asks for a
 * task is one that raises the priority of its own thread and sets a period it keeps itself. What is kept is which thread is in which
 * task, so that the calls are answered, and refused, as they would be for a granted task. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define EXPORT __declspec(dllexport)

/* The share of the processor, in hundredths, that Windows leaves to everything else unless it is told otherwise. */
enum { RESPONSIVENESS = 20, LOWEST_PRIORITY = -2, HIGHEST_PRIORITY = 2, LONGEST_NAME = 64 };

/* A thread in a task. Threads that name the same index are in the same instance of it. */
typedef struct member {
	struct member *next;
	DWORD thread, index;
} member;

static SRWLOCK lock = SRWLOCK_INIT;
static member *members;
static DWORD last_index;

/* The tasks Windows comes with, and those somebody added to its list. */
static BOOL task_exists(const WCHAR *name)
{
	static const WCHAR *const tasks[] = {L"Audio", L"Capture", L"DisplayPostProcessing", L"Distribution", L"Games", L"Playback", L"Pro Audio", L"Window Manager"};
	static const WCHAR list[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Multimedia\\SystemProfile\\Tasks\\";
	WCHAR path[ARRAYSIZE(list) + LONGEST_NAME];
	HKEY key;
	if (!name || !*name || lstrlenW(name) >= LONGEST_NAME)
		return FALSE;
	for (DWORD at = 0; at < ARRAYSIZE(tasks); ++at)
		if (!lstrcmpiW(name, tasks[at]))
			return TRUE;
	lstrcpyW(path, list);
	lstrcatW(path, name);
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &key))
		return FALSE;
	RegCloseKey(key);
	return TRUE;
}

static member **member_of(DWORD thread)
{
	member **place = &members;
	while (*place && (*place)->thread != thread)
		place = &(*place)->next;
	return place;
}

static member **member_by_handle(HANDLE handle)
{
	member **place = &members;
	while (*place && (HANDLE)*place != handle)
		place = &(*place)->next;
	return place;
}

static BOOL refuse(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

/* The index is zero for an instance of its own, which is then told, or one that was told before. */
static HANDLE join(BOOL exists, DWORD *index)
{
	const DWORD thread = GetCurrentThreadId();
	DWORD error = exists ? ERROR_SUCCESS : ERROR_INVALID_TASK_NAME;
	member *made = NULL;
	if (!error && !(made = HeapAlloc(GetProcessHeap(), 0, sizeof *made)))
		error = ERROR_NOT_ENOUGH_MEMORY;
	AcquireSRWLockExclusive(&lock);
	if (!error && *member_of(thread))
		error = ERROR_THREAD_ALREADY_IN_TASK;
	else if (!error && *index > last_index)
		error = ERROR_INVALID_TASK_INDEX;
	if (!error) {
		if (!*index)
			*index = ++last_index;
		made->thread = thread;
		made->index = *index;
		made->next = members;
		members = made;
	}
	ReleaseSRWLockExclusive(&lock);
	if (!error)
		return made;
	if (made)
		HeapFree(GetProcessHeap(), 0, made);
	refuse(error);
	return NULL;
}

static BOOL widen(const char *name, WCHAR *out) { return name && MultiByteToWideChar(CP_ACP, 0, name, -1, out, LONGEST_NAME); }

EXPORT HANDLE WINAPI AvSetMmThreadCharacteristicsW(LPCWSTR task, LPDWORD index) { return join(task_exists(task), index); }

EXPORT HANDLE WINAPI AvSetMmThreadCharacteristicsA(LPCSTR task, LPDWORD index)
{
	WCHAR name[LONGEST_NAME];
	return join(widen(task, name) && task_exists(name), index);
}

EXPORT HANDLE WINAPI AvSetMmMaxThreadCharacteristicsW(LPCWSTR first, LPCWSTR second, LPDWORD index) { return join(task_exists(first) && task_exists(second), index); }

EXPORT HANDLE WINAPI AvSetMmMaxThreadCharacteristicsA(LPCSTR first, LPCSTR second, LPDWORD index)
{
	WCHAR one[LONGEST_NAME], other[LONGEST_NAME];
	return join(widen(first, one) && widen(second, other) && task_exists(one) && task_exists(other), index);
}

static BOOL forget(member **(*find)(void *), void *what)
{
	AcquireSRWLockExclusive(&lock);
	member **const place = find(what), *const found = *place;
	if (found)
		*place = found->next;
	ReleaseSRWLockExclusive(&lock);
	if (found)
		HeapFree(GetProcessHeap(), 0, found);
	return found != NULL;
}

static member **find_thread(void *thread) { return member_of((DWORD)(ULONG_PTR)thread); }

EXPORT BOOL WINAPI AvRevertMmThreadCharacteristics(HANDLE handle) { return forget(member_by_handle, handle) || refuse(ERROR_INVALID_HANDLE); }

static BOOL is_member(HANDLE handle)
{
	AcquireSRWLockShared(&lock);
	const BOOL found = *member_by_handle(handle) != NULL;
	ReleaseSRWLockShared(&lock);
	return found || refuse(ERROR_INVALID_HANDLE);
}

EXPORT BOOL WINAPI AvSetMmThreadPriority(HANDLE handle, int priority)
{
	return is_member(handle) && ((priority >= LOWEST_PRIORITY && priority <= HIGHEST_PRIORITY) || refuse(ERROR_INVALID_PARAMETER));
}

EXPORT BOOL WINAPI AvQuerySystemResponsiveness(HANDLE handle, PULONG value)
{
	if (!is_member(handle))
		return FALSE;
	if (!value)
		return refuse(ERROR_INVALID_PARAMETER);
	*value = RESPONSIVENESS;
	return TRUE;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	(void)instance;
	(void)reserved;
	if (reason == DLL_THREAD_DETACH)
		forget(find_thread, (void *)(ULONG_PTR)GetCurrentThreadId());
	return TRUE;
}
