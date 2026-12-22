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
