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

BOOL WINAPI SHChangeNotification_Unlock(HANDLE handle)
{
	change_lock *const lock = handle;
	if (!lock)
		return FALSE;
	const BOOL done = SHUnlockShared((void *)lock->data);
	LocalFree(lock);
	return done;
}

/* ---- telling ---- */

/* Whether a place that is looked at has the file in it, or is it. */
static BOOL looks_at(const watched *place, const WCHAR *path)
{
	const int length = lstrlenW(place->path);
	if (!length || !path)
		return !length;
	if (CompareStringOrdinal(place->path, length, path, min(length, lstrlenW(path)), TRUE) != CSTR_EQUAL)
		return FALSE;
	const WCHAR *rest = path + length;
	if (*rest && place->path[length - 1] != L'\\' && *rest++ != L'\\')
		return FALSE;
	return place->recursive || !StrChrW(rest, L'\\');
}

static void tell(const watched *place, LONG event, PCIDLIST_ABSOLUTE const *lists, UINT flags)
{
	const DWORD first = lists[0] ? ILGetSize(lists[0]) : 0, second = lists[1] ? ILGetSize(lists[1]) : 0;
	change *const made = LocalAlloc(LPTR, sizeof *made + first + second);
	if (!made)
		return;
	*made = (change){event, first, second};
	CopyMemory(made + 1, lists[0], first);
	CopyMemory((BYTE *)(made + 1) + first, lists[1], second);
	const HANDLE shared = SHAllocShared(made, sizeof *made + first + second, place->process);
	const HWND window = (HWND)(UINT_PTR)place->window;
	DWORD_PTR ignored;
	LocalFree(made);
	if (!shared)
		return;
	const BOOL waits = (flags & SHCNF_FLUSH) && (flags & SHCNF_FLUSHNOWAIT) != SHCNF_FLUSHNOWAIT;
	if (waits ? !SendMessageTimeoutW(window, place->message, (WPARAM)shared, place->process, SMTO_ABORTIFHUNG, PATIENCE, &ignored)
		: !PostMessageW(window, place->message, (WPARAM)shared, place->process))
		SHFreeShared(shared, place->process);
}

/* What an item of a change is: a list, a path in letters of either size, or a number, which goes in a list of its own form. */
static PIDLIST_ABSOLUTE item_list(UINT kind, const void *item, const void *other, BOOL second)
{
	WCHAR wide[MAX_PATH];
	switch (kind) {
	case SHCNF_IDLIST:
		return item ? ILClone(item) : NULL;
	case SHCNF_PATHA:
		return item && MultiByteToWideChar(CP_ACP, 0, item, -1, wide, MAX_PATH) ? SHSimpleIDListFromPath(wide) : NULL;
	case SHCNF_PATHW:
		return item ? SHSimpleIDListFromPath(item) : NULL;
	case SHCNF_DWORD: {
		const DWORD numbers[2] = {(DWORD)(UINT_PTR)item, (DWORD)(UINT_PTR)other};
		BYTE *const list = second ? NULL : CoTaskMemAlloc(12);
		if (!list)
			return NULL;
		ZeroMemory(list, 12);
		*list = 10;
		CopyMemory(list + 2, numbers, sizeof numbers);
		return (PIDLIST_ABSOLUTE)list;
	}
	default:
		return NULL;
	}
}

void WINAPI SHChangeNotify(LONG event, UINT flags, LPCVOID first, LPCVOID second)
{
	const UINT kind = flags & SHCNF_TYPE;
	WCHAR paths[2][MAX_PATH];
	BOOL named[2];
	watched *places = NULL;
	int count = 0;
	/* Most of the time nobody has asked. */
	if (!enter_table(FALSE))
		return;
	for (int index = 0; index < ROOM; ++index)
		count += table_view->places[index].id && table_view->places[index].events & event;
	if (count && (places = LocalAlloc(LMEM_FIXED, count * sizeof *places))) {
		count = 0;
		for (int index = 0; index < ROOM; ++index)
			if (table_view->places[index].id && table_view->places[index].events & event)
				places[count++] = table_view->places[index];
	}
	ReleaseMutex(table_guard);
	if (!places)
		return;
	PIDLIST_ABSOLUTE lists[2] = {item_list(kind, first, second, FALSE), item_list(kind, second, NULL, TRUE)};
	for (int index = 0; index < 2; ++index)
		named[index] = kind != SHCNF_DWORD && lists[index] && raven_path_of_list(lists[index], paths[index]) && *paths[index];
	for (int index = 0; index < count; ++index) {
		BOOL told = FALSE;
		/* A registration is told once, however many of its places the change is in. */
		for (int before = 0; before < index; ++before)
			told |= places[before].id == places[index].id;
		if (told || !(places[index].sources & SHCNRF_ShellLevel))
			continue;
		for (int own = index; own < count && !told; ++own)
			if (places[own].id == places[index].id && ((!named[0] && !named[1]) || (named[0] && looks_at(&places[own], paths[0])) || (named[1] && looks_at(&places[own], paths[1])))) {
				tell(&places[own], event, (PCIDLIST_ABSOLUTE const *)lists, flags);
				told = TRUE;
			}
	}
	ILFree(lists[0]);
	ILFree(lists[1]);
	LocalFree(places);
}
