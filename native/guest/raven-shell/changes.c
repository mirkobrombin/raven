/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: windows that want to be told what changes in the shell, and programs that tell it. Who asked is kept in a table all the
 * programs of the session share; what changed goes to each window's process in memory of its own. */
#include "items.h"

HANDLE WINAPI SHAllocShared(const void *data, DWORD size, DWORD process);
void *WINAPI SHLockShared(HANDLE handle, DWORD process);
BOOL WINAPI SHUnlockShared(void *data);
BOOL WINAPI SHFreeShared(HANDLE handle, DWORD process);

enum { ROOM = 256, PATIENCE = 2000, PRIVATE_MESSAGE = WM_USER + 0x51 };

/* One place a window looks at; a registration has one for each it asked for, all with its number. */
typedef struct {
	DWORD id, process, message, sources;
	LONG events;
	BOOL recursive;
	UINT64 window;
	WCHAR path[MAX_PATH];
} watched;

typedef struct {
	DWORD last;
	watched places[ROOM];
} watch_table;

/* What changed, as it travels: the event and the two lists one after the other. */
typedef struct {
	LONG event;
	DWORD first, second;       /* their sizes, zero for none */
} change;

typedef struct {
	const change *data;
	PIDLIST_ABSOLUTE lists[2];
} change_lock;

/* Windows of the older way get lists only while they are told: a window of ours takes the change and passes it on. */
typedef struct {
	DWORD id;
	HWND target;
	UINT message;
} relay;

static HANDLE table_guard, table_memory;
static watch_table *table_view;

static BOOL enter_table(BOOL create)
{
	if (!table_guard) {
		const HANDLE guard = CreateMutexW(NULL, FALSE, L"Local\\RavenShellChangesGuard");
		if (guard && InterlockedCompareExchangePointer(&table_guard, guard, NULL))
			CloseHandle(guard);
	}
	if (!table_guard || WaitForSingleObject(table_guard, PATIENCE) == WAIT_TIMEOUT)
		return FALSE;
	if (!table_view) {
		table_memory = create ? CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof *table_view, L"Local\\RavenShellChanges")
			: OpenFileMappingW(FILE_MAP_WRITE, FALSE, L"Local\\RavenShellChanges");
		if (table_memory)
			table_view = MapViewOfFile(table_memory, FILE_MAP_WRITE, 0, 0, 0);
	}
	if (!table_view)
		ReleaseMutex(table_guard);
	return table_view != NULL;
}

static LRESULT CALLBACK relay_window(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	relay *const self = (relay *)GetWindowLongPtrW(window, GWLP_USERDATA);
	if (message == PRIVATE_MESSAGE && self) {
		PIDLIST_ABSOLUTE *lists;
		LONG event;
		const HANDLE lock = SHChangeNotification_Lock((HANDLE)wparam, (DWORD)lparam, &lists, &event);
		if (lock) {
			SendMessageW(self->target, self->message, (WPARAM)lists, event);
			SHChangeNotification_Unlock(lock);
		}
		return 0;
	}
	if (message == WM_NCDESTROY) {
		SetWindowLongPtrW(window, GWLP_USERDATA, 0);
		LocalFree(self);
	}
	return DefWindowProcW(window, message, wparam, lparam);
}
