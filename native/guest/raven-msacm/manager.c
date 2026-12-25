/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The drivers of the audio compression manager: those the Drivers32 key names, the converter between kinds of PCM, which is always there, and those a
 * program adds for itself. */
#include "manager.h"

CRITICAL_SECTION manager_lock;
static driver_id *drivers;
static BOOL listed;

static const WCHAR drivers_key[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Drivers32";

static driver_id *append(driver_id *made, BOOL first)
{
	driver_id **at = &drivers;
	made->kind = KIND_DRIVER_ID;
	while (!first && *at)
		at = &(*at)->next;
	made->next = *at;
	return *at = made;
}

static void list_installed(void)
{
	HKEY key;
	WCHAR name[64], library[MAX_PATH];
	if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, drivers_key, 0, KEY_READ, &key)) {
		for (DWORD index = 0;; ++index) {
			DWORD count = ARRAYSIZE(name), size = sizeof library - sizeof(WCHAR), type;
			const LSTATUS status = RegEnumValueW(key, index, name, &count, NULL, &type, (BYTE *)library, &size);
			if (status == ERROR_NO_MORE_ITEMS)
				break;
			if (status || type != REG_SZ || CompareStringOrdinal(name, 6, L"msacm.", 6, TRUE) != CSTR_EQUAL)
				continue;
			library[size / sizeof(WCHAR)] = 0;
			driver_id *const made = ALLOC(sizeof *made);
			if (!made)
				break;
			lstrcpynW(made->library, library, MAX_PATH);
			append(made, FALSE);
		}
		RegCloseKey(key);
	}
	driver_id *const converter = ALLOC(sizeof *converter);
	if (converter) {
		converter->function = pcm_driver;
		append(converter, FALSE);
	}
}

static BOOL usable(driver_id *id)
{
	return !id->failed && driver_ready(id);
}

driver_id *first_driver(void)
{
	if (!listed) {
		listed = TRUE;
		list_installed();
	}
	driver_id *id = drivers;
	while (id && !usable(id))
		id = id->next;
	return id;
}

driver_id *next_driver(const driver_id *before)
{
	driver_id *id = before->next;
	while (id && !usable(id))
		id = id->next;
	return id;
}

driver_id *id_of(HACMDRIVERID handle)
{
	for (driver_id *id = first_driver(); id; id = next_driver(id))
		if ((HACMDRIVERID)id == handle)
			return id;
	return NULL;
}

open_driver *driver_of(HACMDRIVER handle)
{
	for (driver_id *id = drivers; id; id = id->next)
		for (open_driver *each = id->opened; each; each = each->next)
			if ((HACMDRIVER)each == handle)
				return each;
	return NULL;
}
