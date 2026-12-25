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

driver_id *id_of_either(HACMDRIVER handle)
{
	const open_driver *const driver = driver_of(handle);
	return driver ? driver->id : id_of((HACMDRIVERID)handle);
}

static LRESULT call(driver_id *id, DWORD_PTR instance, UINT message, LPARAM first, LPARAM second)
{
	return id->function(instance, (HDRVR)id, message, first, second);
}

LRESULT ask_driver(driver_id *id, UINT message, const void *first, LPARAM second)
{
	return id->function ? call(id, id->own, message, (LPARAM)first, second) : MMSYSERR_NOTSUPPORTED;
}

static DWORD_PTR open_with(driver_id *id, DWORD_PTR own)
{
	acm_open_descriptor about = {sizeof about, ACMDRIVERDETAILS_FCCTYPE_AUDIOCODEC, 0, acmGetVersion(), 0, 0, L"Drivers32", id->library, 0};
	return (DWORD_PTR)call(id, own, DRV_OPEN, 0, (LPARAM)&about);
}

/* Loads a driver when it is needed first, and keeps what it says of itself. */
BOOL driver_ready(driver_id *id)
{
	ACMDRIVERDETAILSW details;
	if (id->loaded)
		return TRUE;
	if (id->failed)
		return FALSE;
	id->failed = TRUE;
	if (!id->function) {
		if (id->window)
			return FALSE;
		id->module = LoadLibraryW(id->library);
		id->function = id->module ? (driver_function)(void *)GetProcAddress(id->module, "DriverProc") : NULL;
	}
	if (!id->function || !call(id, 0, DRV_LOAD, 0, 0))
		return FALSE;
	call(id, 0, DRV_ENABLE, 0, 0);
	if (!(id->own = open_with(id, 0)))
		return FALSE;
	memset(&details, 0, sizeof details);
	details.cbStruct = sizeof details;
	if (ask_driver(id, ACMDM_DRIVER_DETAILS, &details, 0))
		return FALSE;
	/* A driver has to know the formats it says it has. */
	for (DWORD index = 0; index < details.cFormatTags; ++index) {
		ACMFORMATTAGDETAILSW about;
		memset(&about, 0, sizeof about);
		about.cbStruct = sizeof about, about.dwFormatTagIndex = index;
		if (ask_driver(id, ACMDM_FORMATTAG_DETAILS, &about, ACM_FORMATTAGDETAILSF_INDEX))
			return FALSE;
	}
	id->support = details.fdwSupport & ~(ACMDRIVERDETAILS_SUPPORTF_LOCAL | ACMDRIVERDETAILS_SUPPORTF_DISABLED);
	id->tags = details.cFormatTags;
	id->filters = details.cFilterTags;
	id->failed = FALSE;
	id->loaded = TRUE;
	return TRUE;
}

BOOL knows_tag(driver_id *id, DWORD tag)
{
	ACMFORMATTAGDETAILSW about;
	memset(&about, 0, sizeof about);
	about.cbStruct = sizeof about, about.dwFormatTag = tag;
	return !ask_driver(id, ACMDM_FORMATTAG_DETAILS, &about, ACM_FORMATTAGDETAILSF_FORMATTAG);
}

MMRESULT open_instance(driver_id *id, open_driver **out)
{
	open_driver *const made = ALLOC(sizeof *made);
	*out = NULL;
	if (!made)
		return MMSYSERR_NOMEM;
	made->kind = KIND_DRIVER;
	made->id = id;
	if (!(made->instance = open_with(id, id->own))) {
		FREE(made);
		return MMSYSERR_ERROR;
	}
	made->next = id->opened;
	id->opened = made;
	*out = made;
	return MMSYSERR_NOERROR;
}

void close_instance(open_driver *driver)
{
	open_driver **at = &driver->id->opened;
	while (*at && *at != driver)
		at = &(*at)->next;
	if (*at)
		*at = driver->next;
	call(driver->id, driver->instance, DRV_CLOSE, 0, 0);
	driver->kind = 0;
	FREE(driver);
}

/* ---- what programs call ---- */

EXPORT DWORD WINAPI acmGetVersion(void) { return 0x05000000; }

EXPORT MMRESULT WINAPI acmDriverEnum(ACMDRIVERENUMCB callback, DWORD_PTR instance, DWORD flags)
{
	if (!callback)
		return MMSYSERR_INVALPARAM;
	if (flags & ~(ACM_DRIVERENUMF_NOLOCAL | ACM_DRIVERENUMF_DISABLED))
		return MMSYSERR_INVALFLAG;
	for (driver_id *id = first_driver(); id; id = next_driver(id)) {
		if ((id->disabled && !(flags & ACM_DRIVERENUMF_DISABLED)) || (id->local && flags & ACM_DRIVERENUMF_NOLOCAL))
			continue;
		if (!callback((HACMDRIVERID)id, instance, id->support | (id->local ? ACMDRIVERDETAILS_SUPPORTF_LOCAL : 0) | (id->disabled ? ACMDRIVERDETAILS_SUPPORTF_DISABLED : 0)))
			break;
	}
	return MMSYSERR_NOERROR;
}

EXPORT MMRESULT WINAPI acmDriverID(HACMOBJ object, LPHACMDRIVERID out, DWORD flags)
{
	if (!out)
		return MMSYSERR_INVALPARAM;
	if (flags)
		return MMSYSERR_INVALFLAG;
	const open_driver *driver = driver_of((HACMDRIVER)object);
	if (!driver && object && *(const DWORD *)object == KIND_STREAM)
		driver = ((const stream *)object)->driver;
	if (!driver)
		return MMSYSERR_INVALHANDLE;
	*out = (HACMDRIVERID)driver->id;
	return MMSYSERR_NOERROR;
}

EXPORT MMRESULT WINAPI acmDriverOpen(LPHACMDRIVER out, HACMDRIVERID handle, DWORD flags)
{
	open_driver *made;
	if (!out)
		return MMSYSERR_INVALPARAM;
	*out = NULL;
	if (flags)
		return MMSYSERR_INVALFLAG;
	driver_id *const id = id_of(handle);
	if (!id)
		return MMSYSERR_INVALHANDLE;
	if (id->disabled)
		return MMSYSERR_NOTENABLED;
	EnterCriticalSection(&manager_lock);
	const MMRESULT result = open_instance(id, &made);
	LeaveCriticalSection(&manager_lock);
	*out = (HACMDRIVER)made;
	return result;
}

EXPORT MMRESULT WINAPI acmDriverClose(HACMDRIVER handle, DWORD flags)
{
	if (flags)
		return MMSYSERR_INVALFLAG;
	EnterCriticalSection(&manager_lock);
	open_driver *const driver = driver_of(handle);
	const MMRESULT result = !driver ? MMSYSERR_INVALHANDLE : driver->streams ? ACMERR_BUSY : MMSYSERR_NOERROR;
	if (!result)
		close_instance(driver);
	LeaveCriticalSection(&manager_lock);
	return result;
}

EXPORT LRESULT WINAPI acmDriverMessage(HACMDRIVER handle, UINT message, LPARAM first, LPARAM second)
{
	const open_driver *const driver = driver_of(handle);
	driver_id *const id = id_of_either(handle);
	if (!id)
		return MMSYSERR_INVALHANDLE;
	/* A driver's own messages, its questions of configuration and what it shows of itself; the rest is the manager's. */
	if ((message < DRV_USER || message >= ACMDM_FIRST) && message != DRV_QUERYCONFIGURE && message != DRV_CONFIGURE && message != ACMDM_DRIVER_ABOUT)
		return MMSYSERR_INVALPARAM;
	return call(id, driver ? driver->instance : id->own, message, first, second);
}
