/* SPDX-License-Identifier: MIT
 *
 * The installable drivers of Windows 3.1 that programs bring along: a DLL whose DriverProc is told when it is loaded, opened and closed.
 * A name is looked for in the section of system.ini given, then taken as the file itself. With them the calls that go back to the same
 * time: the task functions, now those of threads, and a file renamed through mmio.
 */
#include "winmm_private.h"

typedef struct driver {
	struct driver *next;
	HMODULE module;
	DRIVERPROC proc;
	DWORD_PTR id;
} driver;

static CRITICAL_SECTION driver_lock;
static driver *drivers;

void driver_init(void) { InitializeCriticalSection(&driver_lock); }

static driver *driver_of(HDRVR handle)
{
	EnterCriticalSection(&driver_lock);
	driver *found = drivers;
	while (found && (HDRVR)found != handle)
		found = found->next;
	LeaveCriticalSection(&driver_lock);
	return found;
}

/* How many open drivers a module has. */
static int users(HMODULE module)
{
	int count = 0;
	EnterCriticalSection(&driver_lock);
	for (const driver *each = drivers; each; each = each->next)
		count += each->module == module;
	LeaveCriticalSection(&driver_lock);
	return count;
}

static void driver_free(driver *gone)
{
	EnterCriticalSection(&driver_lock);
	for (driver **link = &drivers; *link; link = &(*link)->next)
		if (*link == gone) {
			*link = gone->next;
			break;
		}
	LeaveCriticalSection(&driver_lock);
	if (!users(gone->module)) {
		gone->proc(0, (HDRVR)gone, DRV_DISABLE, 0, 0);
		gone->proc(0, (HDRVR)gone, DRV_FREE, 0, 0);
	}
	FreeLibrary(gone->module);
	FREE(gone);
}

EXPORT HDRVR WINAPI OpenDriver(LPCWSTR name, LPCWSTR section, LPARAM param)
{
	WCHAR file[MAX_PATH];
	if (!name)
		return NULL;
	GetPrivateProfileStringW(section ? section : L"Drivers32", name, name, file, MAX_PATH, L"system.ini");
	/* What follows the file's name is for the driver. */
	WCHAR *rest = file;
	while (*rest && *rest != L' ')
		++rest;
	if (*rest)
		*rest++ = 0;
	driver *made = ALLOC(sizeof *made);
	if (!made)
		return NULL;
	made->module = LoadLibraryW(file);
	made->proc = made->module ? (DRIVERPROC)GetProcAddress(made->module, "DriverProc") : NULL;
	if (!made->proc) {
		if (made->module)
			FreeLibrary(made->module);
		FREE(made);
		return NULL;
	}
	const BOOL first = !users(made->module);
	EnterCriticalSection(&driver_lock);
	made->next = drivers;
	drivers = made;
	LeaveCriticalSection(&driver_lock);
	if (first && made->proc(0, (HDRVR)made, DRV_LOAD, 0, 0))
		made->proc(0, (HDRVR)made, DRV_ENABLE, 0, 0);
	made->id = (DWORD_PTR)made->proc(0, (HDRVR)made, DRV_OPEN, (LPARAM)rest, param);
	if (made->id)
		return (HDRVR)made;
	driver_free(made);
	return NULL;
}

static WCHAR *widened(const char *text)
{
	const int length = text ? MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0) : 0;
	WCHAR *wide = length > 0 ? ALLOC((SIZE_T)length * sizeof *wide) : NULL;
	if (wide)
		MultiByteToWideChar(CP_ACP, 0, text, -1, wide, length);
	return wide;
}

/* Not in the public headers, and exported all the same. */
EXPORT HDRVR WINAPI OpenDriverA(LPCSTR name, LPCSTR section, LPARAM param)
{
	WCHAR *wide_name = widened(name), *wide_section = widened(section);
	const HDRVR made = OpenDriver(wide_name, wide_section, param);
	if (wide_name)
		FREE(wide_name);
	if (wide_section)
		FREE(wide_section);
	return made;
}

EXPORT LRESULT WINAPI SendDriverMessage(HDRVR handle, UINT message, LPARAM first, LPARAM second)
{
	const driver *driver = driver_of(handle);
	return driver ? driver->proc(driver->id, handle, message, first, second) : 0;
}

EXPORT LRESULT WINAPI CloseDriver(HDRVR handle, LPARAM first, LPARAM second)
{
	driver *driver = driver_of(handle);
	if (!driver || !driver->proc(driver->id, handle, DRV_CLOSE, first, second))
		return FALSE;
	driver_free(driver);
	return TRUE;
}

EXPORT HMODULE WINAPI GetDriverModuleHandle(HDRVR handle)
{
	const driver *driver = driver_of(handle);
	return driver ? driver->module : NULL;
}

EXPORT DWORD WINAPI GetDriverFlags(HDRVR handle) { return driver_of(handle) ? 0x80000000 : 0; }

EXPORT LRESULT WINAPI DefDriverProc(DWORD_PTR id, HDRVR handle, UINT message, LPARAM first, LPARAM second)
{
	/* The messages every driver is told of and may leave alone. */
	return message == DRV_LOAD || message == DRV_ENABLE || message == DRV_DISABLE || message == DRV_FREE || message == DRV_INSTALL ? 1 : 0;
}

EXPORT BOOL WINAPI DriverCallback(DWORD_PTR callback, DWORD flags, HDRVR handle, DWORD message, DWORD_PTR user, DWORD_PTR first,
	DWORD_PTR second)
{
	const notify notify = {(flags & 7) << 16, callback, user};
	if (!callback || !(flags & 7))
		return FALSE;
	notify_send(&notify, (HANDLE)handle, message, first, second);
	return TRUE;
}

/* ----- Names winmm.dll has had since before Windows 95 ----- */

EXPORT HDRVR WINAPI DrvOpen(LPCWSTR name, LPCWSTR section, LPARAM param) { return OpenDriver(name, section, param); }
EXPORT HDRVR WINAPI DrvOpenA(LPCSTR name, LPCSTR section, LPARAM param) { return OpenDriverA(name, section, param); }
EXPORT LRESULT WINAPI DrvClose(HDRVR handle, LPARAM first, LPARAM second) { return CloseDriver(handle, first, second); }
EXPORT LRESULT WINAPI DrvSendMessage(HDRVR handle, UINT message, LPARAM first, LPARAM second) { return SendDriverMessage(handle, message, first, second); }
EXPORT LRESULT WINAPI DrvDefDriverProc(DWORD_PTR id, HDRVR handle, UINT message, LPARAM first, LPARAM second) { return DefDriverProc(id, handle, message, first, second); }
EXPORT HMODULE WINAPI DrvGetModuleHandle(HDRVR handle) { return GetDriverModuleHandle(handle); }

typedef VOID(CALLBACK *task_proc)(DWORD_PTR);

typedef struct task {
	task_proc proc;
	DWORD_PTR param;
} task;

static DWORD WINAPI run_task(void *parameter)
{
	const task task = *(struct task *)parameter;
	FREE(parameter);
	task.proc(task.param);
	return 0;
}

/* A task is a thread, its handle the thread's id; a blocked one waits for a message of its own. */
EXPORT UINT WINAPI mmTaskCreate(task_proc proc, HANDLE *handle, DWORD_PTR param)
{
	task *made = proc ? ALLOC(sizeof *made) : NULL;
	if (!made)
		return MMSYSERR_NOMEM;
	*made = (task){proc, param};
	const HANDLE thread = CreateThread(NULL, 0, run_task, made, 0, NULL);
	if (!thread) {
		FREE(made);
		return MMSYSERR_NOMEM;
	}
	if (handle)
		*handle = thread;
	else
		CloseHandle(thread);
	return MMSYSERR_NOERROR;
}

EXPORT DWORD WINAPI mmGetCurrentTask(void) { return GetCurrentThreadId(); }
EXPORT VOID WINAPI mmTaskYield(void) { Sleep(0); }

EXPORT VOID WINAPI mmTaskBlock(DWORD id)
{
	BOOL(WINAPI *get)(LPMSG, HWND, UINT, UINT) = (void *)user32_function("GetMessageW");
	LRESULT(WINAPI *dispatch)(const MSG *) = (void *)user32_function("DispatchMessageW");
	MSG message;
	while (get && dispatch && get(&message, NULL, 0, 0) > 0) {
		if (!message.hwnd && message.message == WM_USER)
			break;
		dispatch(&message);
	}
}

EXPORT BOOL WINAPI mmTaskSignal(DWORD id)
{
	BOOL(WINAPI *post)(DWORD, UINT, WPARAM, LPARAM) = (void *)user32_function("PostThreadMessageW");
	return post && post(id, WM_USER, 0, 0);
}

static MMRESULT rename_result(BOOL done)
{
	if (done)
		return MMSYSERR_NOERROR;
	const DWORD error = GetLastError();
	return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? MMIOERR_FILENOTFOUND : MMIOERR_CANNOTWRITE;
}

EXPORT MMRESULT WINAPI mmioRenameW(LPCWSTR from, LPCWSTR to, LPCMMIOINFO info, DWORD flags)
{
	return from && to ? rename_result(MoveFileW(from, to)) : MMSYSERR_INVALPARAM;
}

EXPORT MMRESULT WINAPI mmioRenameA(LPCSTR from, LPCSTR to, LPCMMIOINFO info, DWORD flags)
{
	return from && to ? rename_result(MoveFileA(from, to)) : MMSYSERR_INVALPARAM;
}

EXPORT MMRESULT WINAPI timeGetSystemTime(LPMMTIME time, UINT size)
{
	if (!time || size < sizeof *time)
		return TIMERR_STRUCT;
	time->wType = TIME_MS;
	time->u.ms = GetTickCount();
	return TIMERR_NOERROR;
}
