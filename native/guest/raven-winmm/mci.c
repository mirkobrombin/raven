/* SPDX-License-Identifier: MIT */
#include "mci.h"
#include <digitalv.h>

CRITICAL_SECTION mci_lock;
static mci_device *devices;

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
	return mci_installed_named(name);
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
	return mci_installed_for(extension);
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

static void device_link(mci_device *made)
{
	/* The lowest number that no device has, those that are closing included. */
	const mci_device *other;
	made->id = 0;
	do {
		++made->id;
		for (other = devices; other && other->id != made->id; other = other->next)
			;
	} while (other);
	made->next = devices;
	devices = made;
}

/* A device whose type has a driver of its own is in the list before it is open: the driver may ask about it. */
static MCIERROR installed_open(mci_device *made, DWORD_PTR flags, MCI_OPEN_PARMSW *params)
{
	MCI_OPEN_PARMSW plain = {0, 0, made->driver->name, made->path, made->alias};
	device_link(made);
	made->creator = GetCurrentThreadId();
	/* The file may have come in the place of the type. */
	const WCHAR *const element = params ? params->lpstrElementName : NULL;
	if (params && made->path) {
		params->lpstrElementName = made->path;
		flags |= MCI_OPEN_ELEMENT;
	}
	const MCIERROR result = mci_installed_open(made, params ? flags : made->path ? MCI_OPEN_TYPE | MCI_OPEN_ELEMENT : MCI_OPEN_TYPE, params ? params : &plain);
	if (params)
		params->lpstrElementName = element;
	if (result) {
		unlink_device(made);
		device_free(made);
	}
	return result;
}

static MCIERROR device_open(const mci_driver *driver, const WCHAR *path, const WCHAR *alias, BOOL automatic, MCIDEVICEID *id, DWORD_PTR flags,
	MCI_OPEN_PARMSW *params)
{
	const WCHAR *name = alias ? alias : path ? path : driver->name;
	if (mci_named(name))
		return alias ? MCIERR_DUPLICATE_ALIAS : MCIERR_DEVICE_OPEN;
	mci_device *made = ALLOC(sizeof *made);
	if (!made)
		return MCIERR_OUT_OF_MEMORY;
	made->driver = driver;
	made->mode = MCI_MODE_STOP;
	made->format = driver->format;
	made->automatic = automatic;
	made->path = path ? mci_copy(path) : NULL;
	made->alias = alias ? mci_copy(alias) : NULL;
	if (driver->library && !path == !made->path && !alias == !made->alias) {
		const MCIERROR opened = installed_open(made, flags, params);
		if (!opened)
			*id = made->id;
		return opened;
	}
	made->creator = GetCurrentThreadId();
	made->progress = CreateEventW(NULL, FALSE, FALSE, NULL);
	made->idle = CreateEventW(NULL, TRUE, TRUE, NULL);
	MCIERROR result = made->progress && made->idle && !path == !made->path && !alias == !made->alias ? 0 : MCIERR_OUT_OF_MEMORY;
	if (!result)
		result = driver->open(made);
	if (!result && !(made->watcher = CreateThread(NULL, 64 * 1024, watch, made, CREATE_SUSPENDED, NULL)))
		result = MCIERR_OUT_OF_MEMORY;
	if (result) {
		device_free(made);
		return result;
	}
	device_link(made);
	*id = made->id;
	ResumeThread(made->watcher);
	return 0;
}

static void device_close(mci_device *device)
{
	halt(device, MCI_NOTIFY_ABORTED);
	device->closing = TRUE;
	SetEvent(device->progress);
}

MCIERROR mci_open_automatic(const WCHAR *path, MCIDEVICEID *id)
{
	const mci_driver *driver = mci_driver_for(path);
	MCIERROR result = MCIERR_EXTENSION_NOT_FOUND;
	if (driver) {
		EnterCriticalSection(&mci_lock);
		result = device_open(driver, path, NULL, TRUE, id, 0, NULL);
		LeaveCriticalSection(&mci_lock);
	}
	return result;
}

/* ----- The commands ----- */

static MCIERROR command_open(DWORD_PTR flags, MCI_OPEN_PARMSW *params)
{
	const mci_driver *driver = NULL;
	const WCHAR *path = flags & MCI_OPEN_ELEMENT ? params->lpstrElementName : NULL, *type = NULL;
	if (flags & MCI_OPEN_ELEMENT_ID)
		return MCIERR_UNSUPPORTED_FUNCTION;
	if (flags & MCI_OPEN_TYPE_ID) {
		const UINT number = LOWORD((DWORD_PTR)params->lpstrDeviceType);
		if (number < MCI_DEVTYPE_FIRST || number > MCI_DEVTYPE_LAST)
			return MCIERR_INVALID_DEVICE_NAME;
		WCHAR name[64];
		driver = number == mci_wave.type ? &mci_wave : number == mci_sequencer.type ? &mci_sequencer : NULL;
		for (DWORD index = 0; !driver && mci_type_name(index, name, 64); ++index) {
			driver = mci_driver_named(name);
			if (driver && driver->type != number)
				driver = NULL;
		}
		if (!driver)
			return MCIERR_DEVICE_NOT_INSTALLED;
	} else if (flags & MCI_OPEN_TYPE) {
		if (!(type = params->lpstrDeviceType))
			return MCIERR_NULL_PARAMETER_BLOCK;
		driver = mci_driver_named(type);
		/* Programs name a file where the type goes, too. */
		if (!driver && !path && (driver = mci_driver_for(type)))
			path = type;
		if (!driver)
			return !lstrcmpiW(type, L"videodisc") ? MCIERR_DEVICE_NOT_INSTALLED : MCIERR_INVALID_DEVICE_NAME;
	} else if (!path) {
		return MCIERR_MISSING_PARAMETER;
	} else if (!(driver = mci_driver_for(path))) {
		return MCIERR_EXTENSION_NOT_FOUND;
	}
	const WCHAR *alias = flags & MCI_OPEN_ALIAS ? params->lpstrAlias : NULL;
	if ((flags & MCI_OPEN_ALIAS && !alias) || (flags & MCI_OPEN_ELEMENT && !path))
		return MCIERR_NULL_PARAMETER_BLOCK;
	/* A new wave has an empty name for its element. */
	const MCIERROR result = device_open(driver, path && *path ? path : NULL, alias, FALSE, &params->wDeviceID, flags, params);
	/* No driver plays compact discs. */
	return result == MCIERR_CANNOT_LOAD_DRIVER && driver->type == MCI_DEVTYPE_CD_AUDIO ? MCIERR_DEVICE_NOT_INSTALLED : result;
}

/* Plays between the times given, from where the device stands to its end without them. */
static MCIERROR command_play(mci_device *device, DWORD_PTR flags, const MCI_PLAY_PARMS *params)
{
	DWORD from = device->position, to = device->length;
	if (flags & (MCI_FROM | MCI_TO) && !params)
		return MCIERR_NULL_PARAMETER_BLOCK;
	if ((flags & MCI_FROM && !device->driver->to_units(device, device->format, params->dwFrom, &from)) ||
		(flags & MCI_TO && !device->driver->to_units(device, device->format, params->dwTo, &to)))
		return MCIERR_BAD_TIME_FORMAT;
	if (from > device->length || to > device->length || (flags & MCI_FROM && flags & MCI_TO && from > to))
		return MCIERR_OUTOFRANGE;
	/* A paused device that is told to play goes on from where it is. */
	if (device->mode == MCI_MODE_PAUSE && !(flags & (MCI_FROM | MCI_TO))) {
		to = device->until;
		from = device->driver->position(device);
	} else if (device->mode == MCI_MODE_PLAY && !(flags & MCI_FROM)) {
		from = device->driver->position(device);
	}
	halt(device, flags & MCI_NOTIFY ? MCI_NOTIFY_SUPERSEDED : MCI_NOTIFY_ABORTED);
	if (from > to)
		from = to;
	device->until = to;
	device->position = from;
	if (from == to) {
		device->notified = flags & MCI_NOTIFY && params ? (HWND)params->dwCallback : NULL;
		settle(device, MCI_NOTIFY_SUCCESSFUL);
		return 0;
	}
	ResetEvent(device->idle);
	const MCIERROR result = device->driver->start(device, from, to);
	if (result) {
		SetEvent(device->idle);
		return result;
	}
	device->mode = MCI_MODE_PLAY;
	SetEvent(device->progress);
	return 0;
}

static MCIERROR command_record(mci_device *device, DWORD_PTR flags, const MCI_RECORD_PARMS *params)
{
	DWORD from = device->position, to = 0xffffffff;
	if (!device->driver->record)
		return MCIERR_UNSUPPORTED_FUNCTION;
	if (flags & (MCI_FROM | MCI_TO) && !params)
		return MCIERR_NULL_PARAMETER_BLOCK;
	if ((flags & MCI_FROM && !device->driver->to_units(device, device->format, params->dwFrom, &from)) ||
		(flags & MCI_TO && !device->driver->to_units(device, device->format, params->dwTo, &to)))
		return MCIERR_BAD_TIME_FORMAT;
	if (from > device->length || from > to)
		return MCIERR_OUTOFRANGE;
	halt(device, flags & MCI_NOTIFY ? MCI_NOTIFY_SUPERSEDED : MCI_NOTIFY_ABORTED);
	device->until = to;
	ResetEvent(device->idle);
	const MCIERROR result = device->driver->record(device, flags, from, to);
	if (result)
		SetEvent(device->idle);
	else
		device->mode = MCI_MODE_RECORD;
	return result;
}

static MCIERROR command_seek(mci_device *device, DWORD_PTR flags, const MCI_SEEK_PARMS *params)
{
	DWORD to = 0;
	const DWORD_PTR wanted = flags & (MCI_TO | MCI_SEEK_TO_START | MCI_SEEK_TO_END);
	if (!wanted)
		return MCIERR_MISSING_PARAMETER;
	if (wanted & (wanted - 1))
		return MCIERR_FLAGS_NOT_COMPATIBLE;
	if (wanted == MCI_TO && !params)
		return MCIERR_NULL_PARAMETER_BLOCK;
	if (wanted == MCI_TO && !device->driver->to_units(device, device->format, params->dwTo, &to))
		return MCIERR_BAD_TIME_FORMAT;
	if (wanted == MCI_SEEK_TO_END)
		to = device->length;
	if (to > device->length)
		return MCIERR_OUTOFRANGE;
	halt(device, MCI_NOTIFY_ABORTED);
	device->position = to;
	return 0;
}

static DWORD position_of(mci_device *device)
{
	if (device->mode == MCI_MODE_STOP)
		return device->position;
	const DWORD at = device->driver->position(device);
	return at > device->until ? device->until : at;
}

static MCIERROR command_status(mci_device *device, DWORD_PTR flags, MCI_STATUS_PARMS *params)
{
	DWORD value = 0;
	if (!params)
		return MCIERR_NULL_PARAMETER_BLOCK;
	if (!(flags & MCI_STATUS_ITEM))
		return MCIERR_MISSING_PARAMETER;
	/* A wave and a song are each one track. */
	if (flags & MCI_TRACK && params->dwTrack != 1)
		return MCIERR_OUTOFRANGE;
	switch (params->dwItem) {
	case MCI_STATUS_LENGTH:
		device->driver->from_units(device, device->format, device->length, &value);
		break;
	case MCI_STATUS_POSITION:
		device->driver->from_units(device, device->format, flags & (MCI_STATUS_START | MCI_TRACK) ? 0 : position_of(device), &value);
		break;
	case MCI_STATUS_NUMBER_OF_TRACKS:
	case MCI_STATUS_CURRENT_TRACK:
	case MCI_STATUS_MEDIA_PRESENT:
	case MCI_STATUS_READY:
		value = 1;
		break;
	case MCI_STATUS_MODE:
		value = device->mode;
		break;
	case MCI_STATUS_TIME_FORMAT:
		value = device->format;
		break;
	default:
		return device->driver->status(device, params->dwItem, &params->dwReturn);
	}
	params->dwReturn = value;
	return 0;
}

static MCIERROR command_set(mci_device *device, DWORD_PTR flags, const MCI_SET_PARMS *params)
{
	DWORD units;
	if (!params)
		return MCIERR_NULL_PARAMETER_BLOCK;
	if (flags & MCI_SET_TIME_FORMAT) {
		if (!device->driver->to_units(device, params->dwTimeFormat, 0, &units))
			return MCIERR_BAD_TIME_FORMAT;
		device->format = params->dwTimeFormat;
	}
	if (flags & (MCI_SET_DOOR_OPEN | MCI_SET_DOOR_CLOSED | MCI_SET_VIDEO))
		return MCIERR_UNSUPPORTED_FUNCTION;
	/* The bits below are every type's; what is left is the driver's. */
	flags &= ~(DWORD_PTR)0xffff;
	return flags ? device->driver->set(device, flags, params) : 0;
}

static MCIERROR put_text(const WCHAR *text, WCHAR *out, DWORD size)
{
	if (!out || !size)
		return MCIERR_NULL_PARAMETER_BLOCK;
	lstrcpynW(out, text, (int)size);
	return (DWORD)lstrlenW(text) < size ? 0 : MCIERR_PARAM_OVERFLOW;
}

static MCIERROR command_info(mci_device *device, DWORD_PTR flags, MCI_INFO_PARMSW *params)
{
	if (!params)
		return MCIERR_NULL_PARAMETER_BLOCK;
	if (flags & MCI_INFO_PRODUCT)
		return put_text(device->driver->product, params->lpstrReturn, params->dwRetSize);
	if (flags & MCI_INFO_FILE)
		return put_text(device->path ? device->path : L"", params->lpstrReturn, params->dwRetSize);
	return flags & (MCI_INFO_NAME | MCI_INFO_COPYRIGHT | MCI_INFO_MEDIA_UPC | MCI_INFO_MEDIA_IDENTITY) ? MCIERR_UNSUPPORTED_FUNCTION : MCIERR_MISSING_PARAMETER;
}

static MCIERROR command_capability(mci_device *device, DWORD_PTR flags, MCI_GETDEVCAPS_PARMS *params)
{
	if (!params)
		return MCIERR_NULL_PARAMETER_BLOCK;
	if (!(flags & MCI_GETDEVCAPS_ITEM))
		return MCIERR_MISSING_PARAMETER;
	switch (params->dwItem) {
	case MCI_GETDEVCAPS_CAN_RECORD:
		params->dwReturn = device->driver->record != NULL;
		break;
	case MCI_GETDEVCAPS_CAN_SAVE:
		params->dwReturn = device->driver->save != NULL;
		break;
	case MCI_GETDEVCAPS_HAS_AUDIO:
	case MCI_GETDEVCAPS_USES_FILES:
	case MCI_GETDEVCAPS_COMPOUND_DEVICE:
	case MCI_GETDEVCAPS_CAN_PLAY:
		params->dwReturn = TRUE;
		break;
	case MCI_GETDEVCAPS_HAS_VIDEO:
	case MCI_GETDEVCAPS_CAN_EJECT:
		params->dwReturn = FALSE;
		break;
	case MCI_GETDEVCAPS_DEVICE_TYPE:
		params->dwReturn = device->driver->type;
		break;
	case MCI_WAVE_GETDEVCAPS_INPUTS:
	case MCI_WAVE_GETDEVCAPS_OUTPUTS:
		if (device->driver == &mci_wave) {
			params->dwReturn = params->dwItem == MCI_WAVE_GETDEVCAPS_INPUTS ? waveInGetNumDevs() : waveOutGetNumDevs();
			break;
		}
		/* fall through */
	default:
		return MCIERR_UNSUPPORTED_FUNCTION;
	}
	return 0;
}

/* The types there are, or the devices open, of one type or of all: how many, or the name of one, counted from 1. */
static MCIERROR command_sysinfo(MCIDEVICEID id, DWORD_PTR flags, MCI_SYSINFO_PARMSW *params)
{
	WCHAR type[64];
	if (!params || !params->lpstrReturn)
		return MCIERR_NULL_PARAMETER_BLOCK;
	const WCHAR *name = NULL;
	const BOOL all = !params->wDeviceType || params->wDeviceType == (UINT)MCI_ALL_DEVICE_ID;
	DWORD count = 0;
	const mci_device *const asked = flags & MCI_SYSINFO_INSTALLNAME && id != MCI_ALL_DEVICE_ID ? mci_find(id) : NULL;
	if (asked) {
		/* The name its type goes by. */
		name = asked->driver->name;
	} else if (flags & MCI_SYSINFO_OPEN) {
		for (mci_device *device = devices; device; device = device->next)
			if (!device->closing && (all || params->wDeviceType == device->driver->type) && ++count == params->dwNumber)
				name = device->alias ? device->alias : device->path ? device->path : device->driver->name;
	} else {
		for (DWORD index = 0; mci_type_name(index, type, 64); ++index) {
			const mci_driver *const driver = all ? NULL : mci_driver_named(type);
			if ((all || (driver && driver->type == params->wDeviceType)) && ++count == params->dwNumber && !(flags & MCI_SYSINFO_QUANTITY)) {
				name = type;
				break;
			}
		}
	}
	if (flags & MCI_SYSINFO_QUANTITY) {
		if (params->dwRetSize * sizeof(WCHAR) < sizeof count)
			return MCIERR_PARAM_OVERFLOW;
		memcpy(params->lpstrReturn, &count, sizeof count);
		return 0;
	}
	if (!(flags & (MCI_SYSINFO_NAME | MCI_SYSINFO_INSTALLNAME)))
		return MCIERR_MISSING_PARAMETER;
	return name ? put_text(name, params->lpstrReturn, params->dwRetSize) : MCIERR_OUTOFRANGE;
}

static MCIERROR command_device(mci_device *device, UINT message, DWORD_PTR flags, void *params)
{
	switch (message) {
	case MCI_CLOSE:
		device_close(device);
		return 0;
	case MCI_PLAY:
		return command_play(device, flags, params);
	case MCI_RECORD:
		return command_record(device, flags, params);
	case MCI_STOP:
		halt(device, MCI_NOTIFY_ABORTED);
		return 0;
	case MCI_PAUSE:
	case MCI_RESUME:
		if (device->mode == (message == MCI_PAUSE ? MCI_MODE_PLAY : MCI_MODE_PAUSE)) {
			device->driver->pause(device, message == MCI_PAUSE);
			device->mode = message == MCI_PAUSE ? MCI_MODE_PAUSE : MCI_MODE_PLAY;
			return 0;
		}
		return device->mode == (message == MCI_PAUSE ? MCI_MODE_PAUSE : MCI_MODE_PLAY) ? 0 : MCIERR_NONAPPLICABLE_FUNCTION;
	case MCI_SEEK:
		return command_seek(device, flags, params);
	case MCI_STATUS:
		return command_status(device, flags, params);
	case MCI_SET:
		return command_set(device, flags, params);
	case MCI_INFO:
		return command_info(device, flags, params);
	case MCI_GETDEVCAPS:
		return command_capability(device, flags, params);
	case MCI_CUE:
	case MCI_BREAK:
		return 0;
	case MCI_SAVE: {
		const WCHAR *path = flags & MCI_SAVE_FILE && params ? ((MCI_SAVE_PARMSW *)params)->lpfilename : device->path;
		if (!device->driver->save)
			return MCIERR_UNSUPPORTED_FUNCTION;
		return path ? device->driver->save(device, path) : MCIERR_FILENAME_REQUIRED;
	}
	default:
		return MCIERR_UNSUPPORTED_FUNCTION;
	}
}

static MCIERROR installed_command(mci_device *device, UINT message, DWORD_PTR flags, void *params)
{
	if (message != MCI_CLOSE)
		return mci_installed_command(device, message, flags, params);
	if (!device->installed)
		return MCIERR_DEVICE_NOT_READY;
	device->closing = TRUE;
	mci_installed_close(device, flags, params);
	unlink_device(device);
	device_free(device);
	return 0;
}

/* The device with the lowest number above another's, 0 when there is none. */
static MCIDEVICEID next_id(MCIDEVICEID last)
{
	MCIDEVICEID next = 0;
	for (const mci_device *device = devices; device; device = device->next)
		if (!device->closing && device->id > last && (!next || device->id < next))
			next = device->id;
	return next;
}

/* Waits for what the command began, without the lock; the device may close meanwhile. */
static void wait_idle(MCIDEVICEID id)
{
	EnterCriticalSection(&mci_lock);
	const mci_device *device = mci_find(id);
	HANDLE idle = NULL;
	if (device)
		DuplicateHandle(GetCurrentProcess(), device->idle, GetCurrentProcess(), &idle, 0, FALSE, DUPLICATE_SAME_ACCESS);
	LeaveCriticalSection(&mci_lock);
	if (idle) {
		WaitForSingleObject(idle, INFINITE);
		CloseHandle(idle);
	}
}

MCIERROR mci_command(MCIDEVICEID id, UINT message, DWORD_PTR flags, void *params)
{
	const BOOL plays = message == MCI_PLAY || message == MCI_RECORD;
	/* A driver of its own waits and tells by itself. */
	BOOL left = FALSE;
	const HWND window = flags & MCI_NOTIFY && params ? (HWND)((MCI_GENERIC_PARMS *)params)->dwCallback : NULL;
	MCIERROR result = 0;
	EnterCriticalSection(&mci_lock);
	if (message == MCI_OPEN) {
		result = params ? command_open(flags, params) : MCIERR_NULL_PARAMETER_BLOCK;
		if (!result)
			id = ((MCI_OPEN_PARMSW *)params)->wDeviceID;
		const mci_device *device = result ? NULL : mci_find(id);
		left = device && device->installed;
	} else if (message == MCI_SYSINFO) {
		result = command_sysinfo(id, flags, params);
	} else if (id == MCI_ALL_DEVICE_ID) {
		if (message == MCI_STATUS || message == MCI_INFO || message == MCI_GETDEVCAPS)
			result = MCIERR_CANNOT_USE_ALL;
		/* The list may change while a driver works. */
		MCIDEVICEID last = 0, each;
		while (!result && (each = next_id(last))) {
			mci_device *const device = mci_find(each);
			result = device->installed ? installed_command(device, message, flags & ~(DWORD_PTR)MCI_NOTIFY, params) : command_device(device, message, flags, params);
			last = each;
		}
	} else {
		mci_device *device = mci_find(id);
		left = device && device->installed;
		result = !device ? MCIERR_INVALID_DEVICE_ID : left ? installed_command(device, message, flags, params) : command_device(device, message, flags, params);
		if (!left && !result && plays && device->mode != MCI_MODE_STOP)
			device->notified = window;
	}
	LeaveCriticalSection(&mci_lock);
	if (left)
		return result;
	if (!result && !plays)
		notify_window(window, id, MCI_NOTIFY_SUCCESSFUL);
	if (!result && plays && flags & MCI_WAIT)
		wait_idle(id);
	return result;
}

EXPORT MCIERROR WINAPI mciSendCommandW(MCIDEVICEID id, UINT message, DWORD_PTR flags, DWORD_PTR params)
{
	return mci_command(id, message, flags, (void *)params);
}

static WCHAR *widened(const char *text)
{
	const int length = text ? MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0) : 0;
	WCHAR *wide = length > 0 ? ALLOC((SIZE_T)length * sizeof *wide) : NULL;
	if (wide)
		MultiByteToWideChar(CP_ACP, 0, text, -1, wide, length);
	return wide;
}

static MCIERROR open_ansi(DWORD_PTR flags, MCI_OPEN_PARMSA *params)
{
	MCI_DGV_OPEN_PARMSW wide = {params->dwCallback, 0, NULL, NULL, NULL, 0, NULL};
	/* A film's window, whose words only a structure with room for them has. */
	if (flags & MCI_DGV_OPEN_WS)
		wide.dwStyle = ((const MCI_DGV_OPEN_PARMSA *)params)->dwStyle;
	if (flags & MCI_DGV_OPEN_PARENT)
		wide.hWndParent = ((const MCI_DGV_OPEN_PARMSA *)params)->hWndParent;
	WCHAR *type = flags & MCI_OPEN_TYPE && !(flags & MCI_OPEN_TYPE_ID) ? widened(params->lpstrDeviceType) : NULL;
	WCHAR *element = flags & MCI_OPEN_ELEMENT && !(flags & MCI_OPEN_ELEMENT_ID) ? widened(params->lpstrElementName) : NULL;
	WCHAR *alias = flags & MCI_OPEN_ALIAS ? widened(params->lpstrAlias) : NULL;
	wide.lpstrDeviceType = flags & MCI_OPEN_TYPE_ID ? (WCHAR *)params->lpstrDeviceType : type;
	wide.lpstrElementName = element;
	wide.lpstrAlias = alias;
	const MCIERROR result = mci_command(0, MCI_OPEN, flags, &wide);
	params->wDeviceID = wide.wDeviceID;
	WCHAR *const made[] = {type, element, alias};
	for (int index = 0; index < 3; ++index)
		if (made[index])
			FREE(made[index]);
	return result;
}

EXPORT MCIERROR WINAPI mciSendCommandA(MCIDEVICEID id, UINT message, DWORD_PTR flags, DWORD_PTR params)
{
	if (!params)
		return mci_command(id, message, flags, NULL);
	switch (message) {
	case MCI_OPEN:
		return open_ansi(flags, (MCI_OPEN_PARMSA *)params);
	case MCI_INFO:
	case MCI_SYSINFO: {
		/* The two structures begin alike; the number a quantity comes back as is no text. */
		MCI_SYSINFO_PARMSW wide = {0};
		memcpy(&wide, (void *)params, message == MCI_INFO ? sizeof(MCI_INFO_PARMSW) : sizeof wide);
		char *const out = (char *)wide.lpstrReturn;
		if (message == MCI_SYSINFO && flags & MCI_SYSINFO_QUANTITY) {
			wide.dwRetSize /= sizeof(WCHAR);
			return mci_command(id, message, flags, &wide);
		}
		if (!out || !wide.dwRetSize)
			return MCIERR_NULL_PARAMETER_BLOCK;
		WCHAR *text = ALLOC((SIZE_T)wide.dwRetSize * sizeof *text);
		if (!text)
			return MCIERR_OUT_OF_MEMORY;
		wide.lpstrReturn = text;
		const MCIERROR result = mci_command(id, message, flags, &wide);
		if (!WideCharToMultiByte(CP_ACP, 0, text, -1, out, (int)wide.dwRetSize, NULL, NULL))
			out[wide.dwRetSize - 1] = 0;
		FREE(text);
		return result;
	}
	case MCI_WINDOW: {
		const MCI_DGV_WINDOW_PARMSA *const about = (const MCI_DGV_WINDOW_PARMSA *)params;
		if (!(flags & MCI_DGV_WINDOW_TEXT))
			return mci_command(id, message, flags, (void *)params);
		MCI_DGV_WINDOW_PARMSW wide = {about->dwCallback, about->hWnd, about->nCmdShow, widened(about->lpstrText)};
		const MCIERROR result = mci_command(id, message, flags, &wide);
		if (wide.lpstrText)
			FREE(wide.lpstrText);
		return result;
	}
	case MCI_SAVE:
	case MCI_LOAD: {
		if (!(flags & MCI_SAVE_FILE))
			return mci_command(id, message, flags, (void *)params);
		MCI_SAVE_PARMSW wide = {((MCI_SAVE_PARMSA *)params)->dwCallback, NULL};
		WCHAR *path = widened(((MCI_SAVE_PARMSA *)params)->lpfilename);
		wide.lpfilename = path;
		const MCIERROR result = path ? mci_command(id, message, flags, &wide) : MCIERR_FILENAME_REQUIRED;
		if (path)
			FREE(path);
		return result;
	}
	default:
		return mci_command(id, message, flags, (void *)params);
	}
}

EXPORT MCIDEVICEID WINAPI mciGetDeviceIDW(LPCWSTR name)
{
	if (!name)
		return 0;
	if (!lstrcmpiW(name, L"all"))
		return MCI_ALL_DEVICE_ID;
	EnterCriticalSection(&mci_lock);
	const mci_device *device = mci_named(name);
	const MCIDEVICEID id = device ? device->id : 0;
	LeaveCriticalSection(&mci_lock);
	return id;
}

EXPORT MCIDEVICEID WINAPI mciGetDeviceIDA(LPCSTR name)
{
	WCHAR *wide = widened(name);
	const MCIDEVICEID id = mciGetDeviceIDW(wide);
	if (wide)
		FREE(wide);
	return id;
}

/* Elements are opened by name here, never by a number. */
EXPORT MCIDEVICEID WINAPI mciGetDeviceIDFromElementIDW(DWORD element, LPCWSTR type) { return 0; }
EXPORT MCIDEVICEID WINAPI mciGetDeviceIDFromElementIDA(DWORD element, LPCSTR type) { return 0; }

EXPORT HTASK WINAPI mciGetCreatorTask(MCIDEVICEID id)
{
	EnterCriticalSection(&mci_lock);
	const mci_device *device = mci_find(id);
	const DWORD creator = device ? device->creator : 0;
	LeaveCriticalSection(&mci_lock);
	return (HTASK)(DWORD_PTR)creator;
}

EXPORT BOOL WINAPI mciSetYieldProc(MCIDEVICEID id, YIELDPROC yield, DWORD data)
{
	EnterCriticalSection(&mci_lock);
	mci_device *device = mci_find(id);
	if (device) {
		device->yield = yield;
		device->yield_data = data;
	}
	LeaveCriticalSection(&mci_lock);
	return device != NULL;
}

EXPORT YIELDPROC WINAPI mciGetYieldProc(MCIDEVICEID id, LPDWORD data)
{
	EnterCriticalSection(&mci_lock);
	const mci_device *device = mci_find(id);
	const YIELDPROC yield = device ? device->yield : NULL;
	if (device && data)
		*data = device->yield_data;
	LeaveCriticalSection(&mci_lock);
	return yield;
}

/* What a driver keeps with a device. */
EXPORT DWORD_PTR WINAPI mciGetDriverData(MCIDEVICEID id)
{
	EnterCriticalSection(&mci_lock);
	const mci_device *device = mci_find(id);
	const DWORD_PTR data = device ? device->driver_data : 0;
	LeaveCriticalSection(&mci_lock);
	return data;
}

EXPORT BOOL WINAPI mciSetDriverData(MCIDEVICEID id, DWORD_PTR data)
{
	EnterCriticalSection(&mci_lock);
	mci_device *device = mci_find(id);
	if (device)
		device->driver_data = data;
	LeaveCriticalSection(&mci_lock);
	return device != NULL;
}

EXPORT BOOL WINAPI mciDriverNotify(HANDLE window, MCIDEVICEID id, UINT status)
{
	notify_window(window, id, status);
	return TRUE;
}

EXPORT UINT WINAPI mciDriverYield(MCIDEVICEID id)
{
	DWORD data = 0;
	const YIELDPROC yield = mciGetYieldProc(id, &data);
	return yield ? yield(id, data) : 0;
}

/* The command tables are part of the component; a driver of a program's own has none to add. */
EXPORT UINT WINAPI mciLoadCommandResource(HANDLE module, LPCWSTR name, UINT type) { return (UINT)-1; }
EXPORT BOOL WINAPI mciFreeCommandResource(UINT table) { return FALSE; }

/* The command of Windows 3.1's scripts: what goes wrong is shown to the user. */
EXPORT BOOL WINAPI mciExecute(LPCSTR command)
{
	WCHAR text[128];
	const MCIERROR result = mciSendStringA(command, NULL, 0, NULL);
	int(WINAPI *show)(HWND, LPCWSTR, LPCWSTR, UINT) = (void *)user32_function("MessageBoxW");
	if (result && show && mciGetErrorStringW(result, text, 128))
		show(NULL, text, L"MCI", MB_OK | MB_ICONEXCLAMATION);
	return !result;
}
