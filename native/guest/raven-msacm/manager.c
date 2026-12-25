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

EXPORT MMRESULT WINAPI acmDriverAddW(LPHACMDRIVERID out, HINSTANCE module, LPARAM what, DWORD order, DWORD flags)
{
	if (!out)
		return MMSYSERR_INVALPARAM;
	*out = NULL;
	if (flags & ~(ACM_DRIVERADDF_TYPEMASK | ACM_DRIVERADDF_LOCAL | ACM_DRIVERADDF_GLOBAL))
		return MMSYSERR_INVALFLAG;
	const DWORD type = flags & ACM_DRIVERADDF_TYPEMASK;
	if (!what || (type != ACM_DRIVERADDF_FUNCTION && type != ACM_DRIVERADDF_NOTIFYHWND && type != ACM_DRIVERADDF_NAME))
		return MMSYSERR_INVALPARAM;
	first_driver();
	driver_id *const made = ALLOC(sizeof *made);
	if (!made)
		return MMSYSERR_NOMEM;
	made->local = !(flags & ACM_DRIVERADDF_GLOBAL);
	if (type == ACM_DRIVERADDF_FUNCTION) {
		made->function = (driver_function)what;
		made->module = module;
	} else if (type == ACM_DRIVERADDF_NOTIFYHWND) {
		made->window = (HWND)what;
		made->message = order;
		/* It has no formats: it is there to be told of changes. */
		made->failed = TRUE;
	} else {
		HKEY key;
		DWORD size = sizeof made->library;
		if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, drivers_key, 0, KEY_READ, &key) || RegQueryValueExW(key, (const WCHAR *)what, NULL, NULL, (BYTE *)made->library, &size))
			lstrcpynW(made->library, (const WCHAR *)what, MAX_PATH);
		else
			RegCloseKey(key);
	}
	if (!made->window && !driver_ready(made)) {
		FREE(made);
		return MMSYSERR_NODRIVER;
	}
	EnterCriticalSection(&manager_lock);
	append(made, made->local);
	LeaveCriticalSection(&manager_lock);
	if (made->loaded) {
		call(made, made->own, DRV_QUERYCONFIGURE, 0, 0);
		call(made, made->own, ACMDM_DRIVER_ABOUT, -1, 0);
	}
	*out = (HACMDRIVERID)made;
	return MMSYSERR_NOERROR;
}

EXPORT MMRESULT WINAPI acmDriverAddA(LPHACMDRIVERID out, HINSTANCE module, LPARAM what, DWORD order, DWORD flags)
{
	WCHAR name[MAX_PATH];
	if ((flags & ACM_DRIVERADDF_TYPEMASK) != ACM_DRIVERADDF_NAME || !what)
		return acmDriverAddW(out, module, what, order, flags);
	if (!MultiByteToWideChar(CP_ACP, 0, (const char *)what, -1, name, MAX_PATH))
		return MMSYSERR_INVALPARAM;
	return acmDriverAddW(out, module, (LPARAM)name, order, flags);
}

EXPORT MMRESULT WINAPI acmDriverRemove(HACMDRIVERID handle, DWORD flags)
{
	if (flags)
		return MMSYSERR_INVALFLAG;
	EnterCriticalSection(&manager_lock);
	driver_id **at = &drivers;
	while (*at && (HACMDRIVERID)*at != handle)
		at = &(*at)->next;
	driver_id *const id = *at;
	if (!id || id->opened) {
		LeaveCriticalSection(&manager_lock);
		return id ? ACMERR_BUSY : MMSYSERR_INVALHANDLE;
	}
	*at = id->next;
	LeaveCriticalSection(&manager_lock);
	if (id->loaded) {
		call(id, id->own, DRV_CLOSE, 0, 0);
		call(id, id->own, DRV_DISABLE, 0, 0);
		call(id, id->own, DRV_FREE, 0, 0);
	}
	id->kind = 0;
	FREE(id);
	return MMSYSERR_NOERROR;
}

static void tell_of_changes(void)
{
	for (driver_id *id = drivers; id; id = id->next)
		if (id->window)
			PostMessageW(id->window, id->message, 0, 0);
}

EXPORT MMRESULT WINAPI acmDriverPriority(HACMDRIVERID handle, DWORD priority, DWORD flags)
{
	const DWORD able = flags & ACM_DRIVERPRIORITYF_ABLEMASK, defer = flags & ACM_DRIVERPRIORITYF_DEFERMASK;
	if (flags & ~(ACM_DRIVERPRIORITYF_ABLEMASK | ACM_DRIVERPRIORITYF_DEFERMASK) || able == ACM_DRIVERPRIORITYF_ABLEMASK || defer == ACM_DRIVERPRIORITYF_DEFERMASK)
		return MMSYSERR_INVALFLAG;
	if (defer)
		return handle || priority ? MMSYSERR_INVALPARAM : MMSYSERR_NOERROR;
	driver_id *const id = id_of(handle);
	if (!id)
		return MMSYSERR_INVALHANDLE;
	/* A program's own drivers have no place among the others. */
	if (id->local && priority)
		return MMSYSERR_NOTSUPPORTED;
	EnterCriticalSection(&manager_lock);
	if (able)
		id->disabled = able == ACM_DRIVERPRIORITYF_DISABLE;
	if (priority) {
		driver_id **at = &drivers;
		DWORD place = 1;
		while (*at != id)
			at = &(*at)->next;
		*at = id->next;
		for (at = &drivers; *at && ((*at)->local || (priority != (DWORD)-1 && place < priority) || (priority == (DWORD)-1)); at = &(*at)->next)
			place += !(*at)->local;
		id->next = *at;
		*at = id;
	}
	LeaveCriticalSection(&manager_lock);
	tell_of_changes();
	return MMSYSERR_NOERROR;
}

EXPORT MMRESULT WINAPI acmDriverDetailsW(HACMDRIVERID handle, LPACMDRIVERDETAILSW out, DWORD flags)
{
	ACMDRIVERDETAILSW about;
	if (!out || out->cbStruct < 4)
		return MMSYSERR_INVALPARAM;
	if (flags)
		return MMSYSERR_INVALFLAG;
	driver_id *const id = id_of(handle);
	if (!id)
		return MMSYSERR_INVALHANDLE;
	memset(&about, 0, sizeof about);
	about.cbStruct = sizeof about;
	const MMRESULT result = (MMRESULT)ask_driver(id, ACMDM_DRIVER_DETAILS, &about, 0);
	if (result)
		return result;
	about.fdwSupport |= (id->local ? ACMDRIVERDETAILS_SUPPORTF_LOCAL : 0) | (id->disabled ? ACMDRIVERDETAILS_SUPPORTF_DISABLED : 0);
	about.cbStruct = min(out->cbStruct, sizeof about);
	memcpy(out, &about, about.cbStruct);
	return MMSYSERR_NOERROR;
}

static void narrow(char *out, int count, const WCHAR *text)
{
	if (!WideCharToMultiByte(CP_ACP, 0, text, -1, out, count, NULL, NULL))
		out[count - 1] = 0;
}

EXPORT MMRESULT WINAPI acmDriverDetailsA(HACMDRIVERID handle, LPACMDRIVERDETAILSA out, DWORD flags)
{
	ACMDRIVERDETAILSW wide;
	ACMDRIVERDETAILSA about;
	if (!out || out->cbStruct < 4)
		return MMSYSERR_INVALPARAM;
	wide.cbStruct = sizeof wide;
	const MMRESULT result = acmDriverDetailsW(handle, &wide, flags);
	if (result)
		return result;
	memset(&about, 0, sizeof about);
	/* The two begin alike. */
	memcpy(&about, &wide, offsetof(ACMDRIVERDETAILSA, szShortName));
	narrow(about.szShortName, ARRAYSIZE(about.szShortName), wide.szShortName);
	narrow(about.szLongName, ARRAYSIZE(about.szLongName), wide.szLongName);
	narrow(about.szCopyright, ARRAYSIZE(about.szCopyright), wide.szCopyright);
	narrow(about.szLicensing, ARRAYSIZE(about.szLicensing), wide.szLicensing);
	narrow(about.szFeatures, ARRAYSIZE(about.szFeatures), wide.szFeatures);
	about.cbStruct = min(out->cbStruct, sizeof about);
	memcpy(out, &about, about.cbStruct);
	return MMSYSERR_NOERROR;
}

/* ---- numbers ---- */

static DWORD count_drivers(DWORD support, BOOL local, BOOL disabled)
{
	DWORD count = 0;
	for (driver_id *id = first_driver(); id; id = next_driver(id))
		count += id->disabled == disabled && id->local == local && (!support || id->support & support);
	return count;
}

static DWORD largest(driver_id *only, BOOL filters)
{
	DWORD size = 0;
	for (driver_id *id = only ? only : first_driver(); id; id = only ? NULL : next_driver(id)) {
		ACMFORMATTAGDETAILSW format;
		ACMFILTERTAGDETAILSW filter;
		memset(&format, 0, sizeof format);
		memset(&filter, 0, sizeof filter);
		format.cbStruct = sizeof format, filter.cbStruct = sizeof filter;
		if (!filters && !ask_driver(id, ACMDM_FORMATTAG_DETAILS, &format, ACM_FORMATTAGDETAILSF_LARGESTSIZE))
			size = max(size, format.cbFormatSize);
		if (filters && !ask_driver(id, ACMDM_FILTERTAG_DETAILS, &filter, ACM_FILTERTAGDETAILSF_LARGESTSIZE))
			size = max(size, filter.cbFilterSize);
	}
	return size;
}

EXPORT MMRESULT WINAPI acmMetrics(HACMOBJ object, UINT metric, LPVOID out)
{
	DWORD *const value = out;
	driver_id *const id = object ? id_of_either((HACMDRIVER)object) : NULL;
	const BOOL local = metric >= ACM_METRIC_COUNT_LOCAL_DRIVERS && metric <= ACM_METRIC_COUNT_LOCAL_DISABLED;
	if (!out)
		return MMSYSERR_INVALPARAM;
	if (object && !id)
		return MMSYSERR_INVALHANDLE;
	switch (metric) {
	case ACM_METRIC_COUNT_DRIVERS: case ACM_METRIC_COUNT_LOCAL_DRIVERS:
		*value = count_drivers(0, local, FALSE);
		return MMSYSERR_NOERROR;
	case ACM_METRIC_COUNT_CODECS: case ACM_METRIC_COUNT_LOCAL_CODECS:
		*value = count_drivers(ACMDRIVERDETAILS_SUPPORTF_CODEC, local, FALSE);
		return MMSYSERR_NOERROR;
	case ACM_METRIC_COUNT_CONVERTERS: case ACM_METRIC_COUNT_LOCAL_CONVERTERS:
		*value = count_drivers(ACMDRIVERDETAILS_SUPPORTF_CONVERTER, local, FALSE);
		return MMSYSERR_NOERROR;
	case ACM_METRIC_COUNT_FILTERS: case ACM_METRIC_COUNT_LOCAL_FILTERS:
		*value = count_drivers(ACMDRIVERDETAILS_SUPPORTF_FILTER, local, FALSE);
		return MMSYSERR_NOERROR;
	case ACM_METRIC_COUNT_DISABLED: case ACM_METRIC_COUNT_LOCAL_DISABLED:
		*value = count_drivers(0, local, TRUE);
		return MMSYSERR_NOERROR;
	case ACM_METRIC_COUNT_HARDWARE:
		*value = count_drivers(ACMDRIVERDETAILS_SUPPORTF_HARDWARE, FALSE, FALSE);
		return MMSYSERR_NOERROR;
	case ACM_METRIC_MAX_SIZE_FORMAT:
		*value = largest(id, FALSE);
		return MMSYSERR_NOERROR;
	case ACM_METRIC_MAX_SIZE_FILTER:
		*value = largest(id, TRUE);
		return *value ? MMSYSERR_NOERROR : ACMERR_NOTPOSSIBLE;
	case ACM_METRIC_DRIVER_SUPPORT:
		if (!id)
			return MMSYSERR_INVALHANDLE;
		*value = id->support | (id->local ? ACMDRIVERDETAILS_SUPPORTF_LOCAL : 0) | (id->disabled ? ACMDRIVERDETAILS_SUPPORTF_DISABLED : 0);
		return MMSYSERR_NOERROR;
	case ACM_METRIC_DRIVER_PRIORITY:
		if (!id)
			return MMSYSERR_INVALHANDLE;
		*value = 1;
		for (const driver_id *each = first_driver(); each && each != id; each = next_driver(each))
			*value += !each->local;
		return MMSYSERR_NOERROR;
	}
	return MMSYSERR_NOTSUPPORTED;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH) {
		DisableThreadLibraryCalls(instance);
		InitializeCriticalSection(&manager_lock);
	}
	return TRUE;
}
