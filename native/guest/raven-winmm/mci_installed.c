/* SPDX-License-Identifier: MIT
 *
 * The types of the MCI that are drivers of their own: libraries that the MCI32 key names, those of the runtime and those a program
 * brings along. A command goes to the driver as it is, with no lock held: the driver does the waiting and the telling itself.
 */
#include "mci.h"
#include <mmddk.h>

static const WCHAR drivers_key[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\MCI32";
static const WCHAR extensions_key[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\MCI Extensions";

/* The names that need no driver loaded to know what they are. */
static const struct { const WCHAR *name; UINT type; } known[] = {{L"avivideo", MCI_DEVTYPE_DIGITAL_VIDEO}, {L"mpegvideo", MCI_DEVTYPE_DIGITAL_VIDEO},
	{L"cdaudio", MCI_DEVTYPE_CD_AUDIO}, {L"waveaudio", MCI_DEVTYPE_WAVEFORM_AUDIO}, {L"sequencer", MCI_DEVTYPE_SEQUENCER}};

typedef struct installed {
	struct installed *next;
	mci_driver driver;
	WCHAR name[64], library[MAX_PATH];
} installed;

/* Every type found so far; they stay, as devices and answers point to them. */
static installed *types;

/* advapi32 is looked up when a type is asked for, as the component imports nothing beyond the kernel. */
static FARPROC registry_function(const char *name)
{
	const HMODULE advapi32 = LoadLibraryW(L"advapi32.dll");
	return advapi32 ? GetProcAddress(advapi32, name) : NULL;
}

static BOOL read_value(const WCHAR *path, const WCHAR *name, WCHAR *out, DWORD count)
{
	LSTATUS(WINAPI *get)(HKEY, LPCWSTR, LPCWSTR, DWORD, LPDWORD, PVOID, LPDWORD) = (void *)registry_function("RegGetValueW");
	DWORD size = count * sizeof *out;
	return get && !get(HKEY_LOCAL_MACHINE, path, name, RRF_RT_REG_SZ, NULL, out, &size) && *out;
}

BOOL mci_type_name(DWORD index, WCHAR *name, DWORD count)
{
	LSTATUS(WINAPI *open)(HKEY, LPCWSTR, DWORD, REGSAM, PHKEY) = (void *)registry_function("RegOpenKeyExW");
	LSTATUS(WINAPI *each)(HKEY, DWORD, LPWSTR, LPDWORD, LPDWORD, LPDWORD, LPBYTE, LPDWORD) = (void *)registry_function("RegEnumValueW");
	LSTATUS(WINAPI *close)(HKEY) = (void *)registry_function("RegCloseKey");
	static const WCHAR *const always[] = {L"Sequencer", L"WaveAudio"};
	HKEY key;
	BOOL any = FALSE, found = FALSE;
	if (open && each && close && !open(HKEY_LOCAL_MACHINE, drivers_key, 0, KEY_READ, &key)) {
		DWORD first = count, wanted = count;
		any = !each(key, 0, name, &first, NULL, NULL, NULL, NULL);
		found = any && !each(key, index, name, &wanted, NULL, NULL, NULL, NULL);
		close(key);
	}
	if (any || index >= sizeof always / sizeof *always)
		return found;
	lstrcpynW(name, always[index], (int)count);
	return TRUE;
}

/* What a driver says it is, when it is asked. */
static UINT asked_type(const WCHAR *library)
{
	MCI_OPEN_DRIVER_PARMS about = {0, L"", (UINT)-1, 0};
	const HDRVR driver = OpenDriver(library, NULL, (LPARAM)&about);
	if (!driver)
		return 0;
	CloseDriver(driver, 0, 0);
	return about.wType;
}

const mci_driver *mci_installed_named(const WCHAR *name)
{
	WCHAR library[MAX_PATH];
	const mci_driver *found = NULL;
	EnterCriticalSection(&mci_lock);
	for (const installed *each = types; each && !found; each = each->next)
		if (!lstrcmpiW(name, each->name))
			found = &each->driver;
	LeaveCriticalSection(&mci_lock);
	if (found)
		return found;
	if (lstrlenW(name) >= 64 || (!read_value(drivers_key, name, library, MAX_PATH) && !GetPrivateProfileStringW(L"mci", name, L"", library, MAX_PATH, L"system.ini")))
		return NULL;
	installed *made = ALLOC(sizeof *made);
	if (!made)
		return NULL;
	lstrcpyW(made->name, name);
	lstrcpyW(made->library, library);
	made->driver.name = made->name;
	made->driver.library = made->library;
	for (size_t index = 0; index < sizeof known / sizeof *known; ++index)
		if (!lstrcmpiW(name, known[index].name))
			made->driver.type = known[index].type;
	if (!made->driver.type)
		made->driver.type = asked_type(library);
	EnterCriticalSection(&mci_lock);
	made->next = types;
	types = made;
	LeaveCriticalSection(&mci_lock);
	return &made->driver;
}

const mci_driver *mci_installed_for(const WCHAR *extension)
{
	WCHAR name[64], *at = name;
	if (!read_value(extensions_key, extension, name, 64) && !GetPrivateProfileStringW(L"mci extensions", extension, L"", name, 64, L"system.ini"))
		return NULL;
	while (*at && *at != L' ')
		++at;
	*at = 0;
	return mci_driver_named(name);
}

MCIERROR mci_installed_open(mci_device *device, DWORD_PTR flags, MCI_OPEN_PARMSW *params)
{
	WCHAR library[MAX_PATH];
	lstrcpynW(library, device->driver->library, MAX_PATH);
	/* What follows the library's name is for the driver. */
	const WCHAR *rest = L"";
	for (WCHAR *at = library; *at; ++at)
		if (*at == L' ') {
			*at = 0;
			rest = at + 1;
			break;
		}
	MCI_OPEN_DRIVER_PARMS about = {device->id, rest, (UINT)-1, 0};
	LeaveCriticalSection(&mci_lock);
	const HDRVR driver = OpenDriver(library, NULL, (LPARAM)&about);
	MCIERROR result = !driver ? MCIERR_CANNOT_LOAD_DRIVER : 0;
	if (driver) {
		result = (MCIERROR)SendDriverMessage(driver, MCI_OPEN_DRIVER, (LPARAM)flags, (LPARAM)params) & 0xffff;
		if (result)
			CloseDriver(driver, 0, 0);
	}
	EnterCriticalSection(&mci_lock);
	if (!result)
		device->installed = driver;
	return result;
}

/* With the lock held once, which is left while the driver works. */
MCIERROR mci_installed_command(mci_device *device, UINT message, DWORD_PTR flags, void *params)
{
	const HDRVR driver = device->installed;
	if (!driver)
		return MCIERR_DEVICE_NOT_READY;
	++device->users;
	LeaveCriticalSection(&mci_lock);
	const MCIERROR result = (MCIERROR)SendDriverMessage(driver, message, (LPARAM)flags, (LPARAM)params) & 0xffff;
	EnterCriticalSection(&mci_lock);
	--device->users;
	return result;
}

/* The device is marked as closing, so that no new command finds it; those under way end as the driver closes. */
void mci_installed_close(mci_device *device, DWORD_PTR flags, void *params)
{
	const HDRVR driver = device->installed;
	LeaveCriticalSection(&mci_lock);
	SendDriverMessage(driver, MCI_CLOSE_DRIVER, (LPARAM)flags, (LPARAM)params);
	EnterCriticalSection(&mci_lock);
	for (int turn = 0; device->users && turn < 1000; ++turn) {
		LeaveCriticalSection(&mci_lock);
		Sleep(1);
		EnterCriticalSection(&mci_lock);
	}
	LeaveCriticalSection(&mci_lock);
	CloseDriver(driver, 0, 0);
	EnterCriticalSection(&mci_lock);
}

static DWORD WINAPI close_later(void *parameter)
{
	const MCIDEVICEID id = (MCIDEVICEID)(DWORD_PTR)parameter;
	MCI_STATUS_PARMS status = {0, 0, MCI_STATUS_MODE, 0};
	do {
		Sleep(50);
		status.dwReturn = 0;
	} while (!mci_command(id, MCI_STATUS, MCI_STATUS_ITEM, &status) && status.dwReturn != MCI_MODE_STOP && status.dwReturn != MCI_MODE_NOT_READY);
	mci_command(id, MCI_CLOSE, 0, NULL);
	return 0;
}

void mci_close_when_done(MCIDEVICEID id)
{
	const HANDLE thread = CreateThread(NULL, 64 * 1024, close_later, (void *)(DWORD_PTR)id, 0, NULL);
	if (thread)
		CloseHandle(thread);
}
