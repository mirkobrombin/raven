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
