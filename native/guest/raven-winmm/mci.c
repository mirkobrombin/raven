/* SPDX-License-Identifier: MIT */
#include "mci.h"

CRITICAL_SECTION mci_lock;
static mci_device *devices;
static MCIDEVICEID last_id;

void mci_init(void) { InitializeCriticalSection(&mci_lock); }

WCHAR *mci_copy(const WCHAR *text)
{
	WCHAR *copy = ALLOC(((SIZE_T)lstrlenW(text) + 1) * sizeof *copy);
	if (copy)
		lstrcpyW(copy, text);
	return copy;
}

BYTE *mci_read(const WCHAR *path, DWORD *size)
{
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return NULL;
	DWORD high = 0, got = 0;
	*size = GetFileSize(file, &high);
	BYTE *data = high || *size == INVALID_FILE_SIZE ? NULL : ALLOC(*size + 1);
	if (data && (!ReadFile(file, data, *size, &got, NULL) || got != *size)) {
		FREE(data);
		data = NULL;
	}
	CloseHandle(file);
	return data;
}

const mci_driver *mci_driver_named(const WCHAR *name)
{
	static const mci_driver *const drivers[] = {&mci_wave, &mci_sequencer};
	for (int index = 0; index < 2; ++index)
		if (!lstrcmpiW(name, drivers[index]->name))
			return drivers[index];
	return NULL;
}

const mci_driver *mci_driver_for(const WCHAR *path)
{
	const WCHAR *extension = NULL;
	for (const WCHAR *at = path; *at; ++at)
		if (*at == L'.')
			extension = at + 1;
		else if (*at == L'\\' || *at == L'/')
			extension = NULL;
	if (!extension)
		return NULL;
	if (!lstrcmpiW(extension, L"wav"))
		return &mci_wave;
	if (!lstrcmpiW(extension, L"mid") || !lstrcmpiW(extension, L"midi") || !lstrcmpiW(extension, L"rmi"))
		return &mci_sequencer;
	return NULL;
}

mci_device *mci_find(MCIDEVICEID id)
{
	for (mci_device *device = devices; device; device = device->next)
		if (device->id == id && !device->closing)
			return device;
	return NULL;
}

/* By its alias; a device without one goes by its file, or its type when it has none. */
mci_device *mci_named(const WCHAR *name)
{
	for (mci_device *device = devices; device; device = device->next) {
		const WCHAR *own = device->alias ? device->alias : device->path ? device->path : device->driver->name;
		if (!device->closing && !lstrcmpiW(name, own))
			return device;
	}
	return NULL;
}

/* ----- Telling the program ----- */

static void notify_window(HWND window, MCIDEVICEID id, WPARAM how)
{
	BOOL(WINAPI *post)(HWND, UINT, WPARAM, LPARAM) = (void *)user32_function("PostMessageW");
	if (window && post)
		post(window, MM_MCINOTIFY, how, (LPARAM)id);
}

/* Ends a play's wait to be told of, for the reason given. */
static void settle(mci_device *device, WPARAM how)
{
	const HWND window = device->notified;
	device->notified = NULL;
	notify_window(window, device->id, how);
}

/* ----- Playing ----- */

/* Stops what plays where it is; the position stays there. */
static void halt(mci_device *device, WPARAM how)
{
	if (device->mode == MCI_MODE_PLAY || device->mode == MCI_MODE_PAUSE || device->mode == MCI_MODE_RECORD) {
		device->position = device->driver->position(device);
		if (device->mode != MCI_MODE_RECORD && device->position > device->until)
			device->position = device->until;
		device->driver->stop(device);
	}
	device->mode = MCI_MODE_STOP;
	settle(device, how);
	SetEvent(device->idle);
}

static void device_free(mci_device *device)
{
	if (device->media)
		device->driver->close(device);
	if (device->progress)
		CloseHandle(device->progress);
	if (device->idle)
		CloseHandle(device->idle);
	if (device->path)
		FREE(device->path);
	if (device->alias)
		FREE(device->alias);
	FREE(device);
}

static void unlink_device(mci_device *gone)
{
	for (mci_device **link = &devices; *link; link = &(*link)->next)
		if (*link == gone) {
			*link = gone->next;
			return;
		}
}

/* Watches one device: what plays ends when its driver says so, and a device that is closing goes with this thread. */
static DWORD WINAPI watch(void *parameter)
{
	mci_device *device = parameter;
	for (;;) {
		WaitForSingleObject(device->progress, INFINITE);
		EnterCriticalSection(&mci_lock);
		if (!device->closing && device->mode == MCI_MODE_PLAY && device->driver->finished(device)) {
			device->driver->stop(device);
			device->position = device->until;
			device->mode = MCI_MODE_STOP;
			device->closing = device->automatic;
			settle(device, MCI_NOTIFY_SUCCESSFUL);
			SetEvent(device->idle);
		} else if (!device->closing && device->mode == MCI_MODE_RECORD && device->driver->finished(device)) {
			halt(device, MCI_NOTIFY_SUCCESSFUL);
		}
		const BOOL leave = device->closing;
		if (leave)
			unlink_device(device);
		LeaveCriticalSection(&mci_lock);
		if (leave)
			break;
	}
	CloseHandle(device->watcher);
	device_free(device);
	return 0;
}
