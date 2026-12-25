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

static HWND make_relay(HWND target, UINT message)
{
	static const WCHAR name[] = L"RavenShellChange";
	const WNDCLASSW class = {.lpfnWndProc = relay_window, .hInstance = GetModuleHandleW(L"shell32.dll"), .lpszClassName = name};
	relay *const self = LocalAlloc(LPTR, sizeof *self);
	if (!self)
		return NULL;
	*self = (relay){0, target, message};
	RegisterClassW(&class);
	const HWND window = CreateWindowExW(0, name, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, class.hInstance, NULL);
	if (window)
		SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)self);
	else
		LocalFree(self);
	return window;
}

ULONG WINAPI SHChangeNotifyRegister(HWND window, int sources, LONG events, UINT message, int count, const SHChangeNotifyEntry *entries)
{
	DWORD id = 0;
	int left = count;
	if (!IsWindow(window) || count <= 0 || !entries)
		return 0;
	const HWND told = sources & SHCNRF_NewDelivery ? window : make_relay(window, message);
	if (!told)
		return 0;
	if (enter_table(TRUE)) {
		int free_places = 0;
		for (int index = 0; index < ROOM; ++index) {
			watched *const place = &table_view->places[index];
			/* What programs that ended without a word left behind. */
			if (place->id && !IsWindow((HWND)(UINT_PTR)place->window))
				place->id = 0;
			free_places += !place->id;
		}
		if (free_places >= count) {
			while (!(id = ++table_view->last))
				;
			for (int index = 0; index < ROOM && left; ++index) {
				watched *const place = &table_view->places[index];
				if (place->id)
					continue;
				const SHChangeNotifyEntry *const entry = &entries[--left];
				*place = (watched){id, GetCurrentProcessId(), told == window ? message : PRIVATE_MESSAGE, (DWORD)sources, events, entry->fRecursive, (UINT_PTR)told, L""};
				if (entry->pidl && !raven_path_of_list(entry->pidl, place->path))
					*place->path = 0;
			}
		}
		ReleaseMutex(table_guard);
	}
	if (!id && told != window)
		DestroyWindow(told);
	return id;
}

BOOL WINAPI SHChangeNotifyDeregister(ULONG id)
{
	HWND relayed = NULL;
	if (!id || !enter_table(FALSE))
		return FALSE;
	/* One that is gone already is as good as one that goes now. */
	const BOOL known = id <= table_view->last;
	for (int index = 0; index < ROOM; ++index) {
		watched *const place = &table_view->places[index];
		if (place->id != id || place->process != GetCurrentProcessId())
			continue;
		if (!(place->sources & SHCNRF_NewDelivery))
			relayed = (HWND)(UINT_PTR)place->window;
		place->id = 0;
	}
	ReleaseMutex(table_guard);
	if (relayed)
		PostMessageW(relayed, WM_CLOSE, 0, 0);
	return known;
}

HANDLE WINAPI SHChangeNotification_Lock(HANDLE handle, DWORD process, PIDLIST_ABSOLUTE **lists, LONG *event)
{
	change_lock *const lock = LocalAlloc(LPTR, sizeof *lock);
	if (lock)
		lock->data = SHLockShared(handle, process);
	if (!lock || !lock->data) {
		LocalFree(lock);
		return NULL;
	}
	BYTE *const bytes = (BYTE *)(lock->data + 1);
	lock->lists[0] = lock->data->first ? (PIDLIST_ABSOLUTE)bytes : NULL;
	lock->lists[1] = lock->data->second ? (PIDLIST_ABSOLUTE)(bytes + lock->data->first) : NULL;
	if (lists)
		*lists = lock->lists;
	if (event)
		*event = lock->data->event;
	/* The window that is told is the only one who has it: it goes with the lock. */
	SHFreeShared(handle, process);
	return lock;
}
