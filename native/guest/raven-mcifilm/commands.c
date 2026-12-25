/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The commands of the two drivers, each as Windows' driver of that name answers it, and their DriverProc. */
#include "film.h"

/* ---- time ---- */

static BOOL to_units(const film *self, DWORD value, DWORD *out)
{
	if (self->format == MCI_FORMAT_FRAMES || !self->picture)
		*out = value;
	else
		*out = (DWORD)((value * 10000LL + self->frame / 2) / self->frame);
	return *out <= self->length;
}

static DWORD from_units(const film *self, DWORD units)
{
	return self->format == MCI_FORMAT_FRAMES || !self->picture ? units : (DWORD)((units * self->frame + 5000) / 10000);
}

/* ---- playing ---- */

static MCIERROR play(film *self, DWORD_PTR flags, const MCI_PLAY_PARMS *params)
{
	const BOOL back = (flags & MCI_DGV_PLAY_REVERSE) != 0;
	DWORD from = film_position(self), to = back ? 0 : self->length;
	if (back && !IS_AVI)
		return MCIERR_UNSUPPORTED_FUNCTION;
	if (flags & (MCI_FROM | MCI_TO | MCI_NOTIFY) && !params)
		return MCIERR_NULL_PARAMETER_BLOCK;
	if ((flags & MCI_FROM && !to_units(self, params->dwFrom, &from)) || (flags & MCI_TO && !to_units(self, params->dwTo, &to)))
		return MCIERR_OUTOFRANGE;
	/* A paused film that is told to play goes on to where it was going. */
	if (self->mode == MCI_MODE_PAUSE && !(flags & (MCI_FROM | MCI_TO)))
		to = self->until;
	film_halt(self, flags & MCI_NOTIFY ? MCI_NOTIFY_SUPERSEDED : MCI_NOTIFY_ABORTED);
	self->notified = flags & MCI_NOTIFY ? (HWND)params->dwCallback : NULL;
	self->repeats = (flags & MCI_DGV_PLAY_REPEAT) != 0;
	self->reverse = back;
	film_fill_screen(self, self->picture && flags & PLAY_WHOLE_SCREEN);
	/* Again from the start, not from where this time began. */
	const MCIERROR result = film_start(self, from, to);
	if (self->repeats && !(flags & MCI_FROM) && !back)
		self->from = 0;
	if (result)
		self->notified = NULL;
	return result;
}

static MCIERROR seek(film *self, DWORD_PTR flags, const MCI_SEEK_PARMS *params)
{
	const DWORD_PTR wanted = flags & (MCI_TO | MCI_SEEK_TO_START | MCI_SEEK_TO_END);
	DWORD to = 0;
	if (!wanted)
		return MCIERR_MISSING_PARAMETER;
	if (wanted & (wanted - 1))
		return MCIERR_FLAGS_NOT_COMPATIBLE;
	if (wanted == MCI_TO && !params)
		return MCIERR_NULL_PARAMETER_BLOCK;
	if (wanted == MCI_TO && !to_units(self, params->dwTo, &to))
		return MCIERR_OUTOFRANGE;
	film_seek(self, wanted == MCI_SEEK_TO_END ? self->length : to);
	return 0;
}

static MCIERROR step(film *self, DWORD_PTR flags, const MCI_DGV_STEP_PARMS *params)
{
	LONGLONG by = flags & MCI_DGV_STEP_FRAMES && params ? (LONG)params->dwFrames : 1;
	if (!self->picture)
		return MCIERR_UNSUPPORTED_FUNCTION;
	if (flags & MCI_DGV_STEP_REVERSE)
		by = -by;
	by += film_position(self);
	if (by < 0 || by > self->length)
		return MCIERR_OUTOFRANGE;
	film_seek(self, (DWORD)by);
	return 0;
}

/* ---- asking ---- */

static MCIERROR status(film *self, DWORD_PTR flags, MCI_STATUS_PARMS *params)
{
	DWORD_PTR value = 0;
	if (!params)
		return MCIERR_NULL_PARAMETER_BLOCK;
	if (!(flags & MCI_STATUS_ITEM))
		return MCIERR_MISSING_PARAMETER;
	if (flags & MCI_TRACK && params->dwTrack != 1)
		return MCIERR_OUTOFRANGE;
	const DWORD rate = self->picture ? (DWORD)((10000000000LL + self->frame / 2) / self->frame) : 0;
	switch (params->dwItem) {
	case MCI_STATUS_LENGTH: value = from_units(self, self->length); break;
	case MCI_STATUS_POSITION: value = flags & (MCI_STATUS_START | MCI_TRACK) ? 0 : from_units(self, film_position(self)); break;
	case MCI_STATUS_MODE: value = self->mode; break;
	case MCI_STATUS_TIME_FORMAT: value = self->format; break;
	case MCI_STATUS_READY:
	case MCI_STATUS_NUMBER_OF_TRACKS:
	case MCI_STATUS_CURRENT_TRACK:
	case MCI_DGV_STATUS_FORWARD: value = 1; break;
	case MCI_STATUS_MEDIA_PRESENT: value = self->graph != NULL; break;
	case MCI_DGV_STATUS_HWND: value = (DWORD_PTR)self->shown; break;
	case MCI_DGV_STATUS_FRAME_RATE: value = flags & MCI_DGV_STATUS_NOMINAL ? rate : (DWORD)((LONGLONG)rate * self->speed / 1000); break;
	case MCI_DGV_STATUS_SPEED: value = self->speed; break;
	case MCI_DGV_STATUS_AUDIO: value = IS_AVI && !self->sound ? FALSE : !self->muted; break;
	case MCI_DGV_STATUS_VIDEO: value = !self->dark; break;
	case MCI_DGV_STATUS_VOLUME: value = self->volume; break;
	case MCI_DGV_STATUS_MONITOR: value = MCI_DGV_MONITOR_FILE; break;
	case MCI_DGV_STATUS_UNSAVED: value = FALSE; break;
	case MCI_DGV_STATUS_WINDOW_VISIBLE: value = IsWindowVisible(self->shown); break;
	case MCI_DGV_STATUS_WINDOW_MINIMIZED: value = IsIconic(self->shown); break;
	case MCI_DGV_STATUS_WINDOW_MAXIMIZED: value = IsZoomed(self->shown); break;
	case MCI_DGV_STATUS_AUDIO_STREAM: value = !IS_AVI || self->sound; break;
	case MCI_DGV_STATUS_VIDEO_STREAM:
		if (IS_AVI)
			return MCIERR_UNSUPPORTED_FUNCTION;
		value = 1;
		break;
	case MCI_DGV_STATUS_SEEK_EXACTLY:
		if (!IS_AVI)
			return MCIERR_UNSUPPORTED_FUNCTION;
		value = self->exact;
		break;
	case MCI_DGV_STATUS_BITSPERPEL:
		if (!IS_AVI)
			return MCIERR_UNSUPPORTED_FUNCTION;
		value = (DWORD)self->depth;
		break;
	case MCI_DGV_STATUS_PAUSE_MODE:
		if (self->mode != MCI_MODE_PAUSE)
			return MCIERR_NONAPPLICABLE_FUNCTION;
		value = MCI_MODE_PLAY;
		break;
	default:
		return MCIERR_UNSUPPORTED_FUNCTION;
	}
	params->dwReturn = value;
	return 0;
}

static MCIERROR capability(DWORD_PTR flags, MCI_GETDEVCAPS_PARMS *params)
{
	if (!params)
		return MCIERR_NULL_PARAMETER_BLOCK;
	if (!(flags & MCI_GETDEVCAPS_ITEM))
		return MCIERR_MISSING_PARAMETER;
	switch (params->dwItem) {
	case MCI_GETDEVCAPS_CAN_PLAY:
	case MCI_GETDEVCAPS_HAS_AUDIO:
	case MCI_GETDEVCAPS_HAS_VIDEO:
	case MCI_GETDEVCAPS_USES_FILES:
	case MCI_GETDEVCAPS_COMPOUND_DEVICE:
	case MCI_DGV_GETDEVCAPS_CAN_STRETCH:
	case MCI_DGV_GETDEVCAPS_CAN_TEST: params->dwReturn = TRUE; return 0;
	case MCI_GETDEVCAPS_CAN_RECORD:
	case MCI_GETDEVCAPS_CAN_SAVE:
	case MCI_GETDEVCAPS_CAN_EJECT:
	case MCI_DGV_GETDEVCAPS_CAN_FREEZE:
	case MCI_DGV_GETDEVCAPS_CAN_LOCK:
	case MCI_DGV_GETDEVCAPS_HAS_STILL: params->dwReturn = FALSE; return 0;
	case MCI_DGV_GETDEVCAPS_CAN_REVERSE: params->dwReturn = IS_AVI; return 0;
	case MCI_GETDEVCAPS_DEVICE_TYPE: params->dwReturn = MCI_DEVTYPE_DIGITAL_VIDEO; return 0;
	case MCI_DGV_GETDEVCAPS_MAX_WINDOWS:
		if (IS_AVI)
			break;
		params->dwReturn = 1;
		return 0;
	}
	return MCIERR_UNSUPPORTED_FUNCTION;
}

static MCIERROR information(const film *self, DWORD_PTR flags, MCI_INFO_PARMSW *params)
{
	WCHAR text[MAX_PATH];
	if (!params || !params->lpstrReturn || !params->dwRetSize)
		return MCIERR_NULL_PARAMETER_BLOCK;
	if (flags & MCI_INFO_PRODUCT)
		lstrcpynW(text, IS_AVI ? L"Video for Windows" : L"DirectShow", MAX_PATH);
	else if (flags & MCI_INFO_FILE)
		lstrcpynW(text, self->path, MAX_PATH);
	else if (flags & MCI_INFO_VERSION)
		lstrcpynW(text, IS_AVI ? L"1.1" : L"6.04.2600.0", MAX_PATH);
	else if (flags & MCI_DGV_INFO_TEXT)
		GetWindowTextW(self->shown, text, MAX_PATH);
	else
		return flags & (MCI_DGV_INFO_ITEM | MCI_INFO_NAME | MCI_INFO_COPYRIGHT | MCI_INFO_MEDIA_UPC | MCI_INFO_MEDIA_IDENTITY) ? MCIERR_UNSUPPORTED_FUNCTION : MCIERR_MISSING_PARAMETER;
	lstrcpynW(params->lpstrReturn, text, (int)params->dwRetSize);
	return (DWORD)lstrlenW(text) < params->dwRetSize ? 0 : MCIERR_PARAM_OVERFLOW;
}

/* ---- setting ---- */

static MCIERROR set(film *self, DWORD_PTR flags, const MCI_DGV_SET_PARMS *params)
{
	if (!params)
		return MCIERR_NULL_PARAMETER_BLOCK;
	if (flags & (MCI_SET_DOOR_OPEN | MCI_SET_DOOR_CLOSED | MCI_DGV_SET_STILL | MCI_DGV_SET_FILEFORMAT))
		return MCIERR_UNSUPPORTED_FUNCTION;
	if (flags & MCI_SET_TIME_FORMAT) {
		if (params->dwTimeFormat != MCI_FORMAT_MILLISECONDS && (params->dwTimeFormat != MCI_FORMAT_FRAMES || !self->picture))
			return MCIERR_BAD_TIME_FORMAT;
		self->format = params->dwTimeFormat;
	}
	if (flags & (MCI_SET_AUDIO | MCI_SET_VIDEO) && !(flags & (MCI_SET_ON | MCI_SET_OFF)))
		return MCIERR_MISSING_PARAMETER;
	if (flags & MCI_SET_AUDIO) {
		/* A film without sound still knows what it was told. */
		self->muted = (flags & MCI_SET_OFF) != 0;
		if (!IS_AVI && !self->sound)
			return MCIERR_INTERNAL;
		film_set_volume(self);
	}
	if (flags & MCI_SET_VIDEO && IS_AVI)
		self->dark = (flags & MCI_SET_OFF) != 0;
	if (flags & MCI_DGV_SET_SEEK_EXACTLY)
		self->exact = !(flags & MCI_SET_OFF);
	if (flags & MCI_DGV_SET_SPEED)
		film_set_speed(self, params->dwSpeed);
	return 0;
}

static MCIERROR set_sound(film *self, DWORD_PTR flags, const MCI_DGV_SETAUDIO_PARMSW *params)
{
	if (IS_AVI && !self->sound)
		return MCIERR_UNSUPPORTED_FUNCTION;
	if (flags & MCI_DGV_SETAUDIO_ITEM) {
		if (!params)
			return MCIERR_NULL_PARAMETER_BLOCK;
		if (params->dwItem != MCI_DGV_SETAUDIO_VOLUME)
			return MCIERR_UNSUPPORTED_FUNCTION;
		if (!(flags & MCI_DGV_SETAUDIO_VALUE))
			return MCIERR_MISSING_PARAMETER;
		if (params->dwValue > 1000)
			return MCIERR_OUTOFRANGE;
		self->volume = params->dwValue;
	} else if (flags & (MCI_SET_ON | MCI_SET_OFF)) {
		if (!self->sound)
			return MCIERR_INTERNAL;
		self->muted = (flags & MCI_SET_OFF) != 0;
	} else {
		return MCIERR_MISSING_PARAMETER;
	}
	film_set_volume(self);
	return 0;
}

static MCIERROR set_picture(film *self, DWORD_PTR flags)
{
	if (flags & (MCI_DGV_SETVIDEO_ITEM | MCI_DGV_SETVIDEO_VALUE))
		return MCIERR_UNSUPPORTED_FUNCTION;
	if (!(flags & (MCI_SET_ON | MCI_SET_OFF)))
		return MCIERR_MISSING_PARAMETER;
	if (IS_AVI)
		self->dark = (flags & MCI_SET_OFF) != 0;
	return 0;
}

/* ---- where it is shown ---- */

/* The rectangles of these commands are a corner and a size. */
static void tell_place(MCI_DGV_RECT_PARMS *params, LONG left, LONG top, LONG width, LONG height) { SetRect(&params->rc, left, top, width, height); }

static MCIERROR where(film *self, DWORD_PTR flags, MCI_DGV_RECT_PARMS *params)
{
	RECT place;
	if (!params)
		return MCIERR_NULL_PARAMETER_BLOCK;
	if (flags & (MCI_DGV_WHERE_FRAME | MCI_DGV_WHERE_VIDEO))
		return MCIERR_UNSUPPORTED_FUNCTION;
	if (flags & MCI_DGV_WHERE_SOURCE) {
		if (flags & MCI_DGV_WHERE_MAX)
			tell_place(params, 0, 0, self->size.cx, self->size.cy);
		else
			params->rc = self->source;
	} else if (flags & MCI_DGV_WHERE_DESTINATION) {
		params->rc = self->target;
		if (flags & MCI_DGV_WHERE_MAX)
			GetClientRect(self->shown, &params->rc);
	} else if (flags & MCI_DGV_WHERE_WINDOW) {
		if (flags & MCI_DGV_WHERE_MAX) {
			tell_place(params, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
			return 0;
		}
		GetWindowRect(self->shown, &place);
		const HWND parent = GetWindowLongW(self->shown, GWL_STYLE) & WS_CHILD ? GetParent(self->shown) : NULL;
		if (parent)
			MapWindowPoints(NULL, parent, (POINT *)&place, 2);
		tell_place(params, place.left, place.top, place.right - place.left, place.bottom - place.top);
	} else {
		return MCIERR_MISSING_PARAMETER;
	}
	return 0;
}

static MCIERROR put(film *self, DWORD_PTR flags, const MCI_DGV_RECT_PARMS *params)
{
	RECT place = {0, 0, 0, 0};
	const BOOL given = (flags & MCI_DGV_RECT) != 0;
	if (flags & (MCI_DGV_PUT_FRAME | MCI_DGV_PUT_VIDEO))
		return MCIERR_UNSUPPORTED_FUNCTION;
	if (given && !params)
		return MCIERR_NULL_PARAMETER_BLOCK;
	if (given)
		place = params->rc;
	if (flags & MCI_DGV_PUT_SOURCE) {
		if (!given)
			SetRect(&place, 0, 0, self->size.cx, self->size.cy);
		else if (place.left < 0 || place.top < 0 || place.right <= 0 || place.bottom <= 0 || place.right > self->size.cx - place.left || place.bottom > self->size.cy - place.top)
			return MCIERR_OUTOFRANGE;
		self->source = place;
	} else if (flags & MCI_DGV_PUT_DESTINATION) {
		if (!given)
			GetClientRect(self->shown, &place);
		self->target = place;
	} else if (flags & (MCI_DGV_PUT_WINDOW | MCI_DGV_PUT_CLIENT)) {
		const DWORD style = GetWindowLongW(self->shown, GWL_STYLE);
		if (!given || flags & MCI_DGV_PUT_CLIENT) {
			RECT frame = {0, 0, given ? place.right : self->size.cx, given ? place.bottom : self->size.cy};
			AdjustWindowRectEx(&frame, style, !(style & WS_CHILD) && GetMenu(self->shown), GetWindowLongW(self->shown, GWL_EXSTYLE));
			place.right = frame.right - frame.left, place.bottom = frame.bottom - frame.top;
		}
		SetWindowPos(self->shown, NULL, place.left, place.top, place.right, place.bottom, SWP_NOZORDER | SWP_NOACTIVATE | (given ? 0 : SWP_NOMOVE));
		return 0;
	} else {
		return MCIERR_MISSING_PARAMETER;
	}
	film_place(self);
	return 0;
}

static MCIERROR window(film *self, DWORD_PTR flags, const MCI_DGV_WINDOW_PARMSW *params)
{
	if (flags & (MCI_DGV_WINDOW_HWND | MCI_DGV_WINDOW_STATE | MCI_DGV_WINDOW_TEXT) && !params)
		return MCIERR_NULL_PARAMETER_BLOCK;
	if (flags & MCI_DGV_WINDOW_HWND) {
		if (params->hWnd && !IsWindow(params->hWnd))
			return MCIERR_NO_WINDOW;
		film_set_window(self, params->hWnd);
	}
	if (flags & MCI_DGV_WINDOW_STATE)
		ShowWindow(self->shown, (int)params->nCmdShow);
	if (flags & MCI_DGV_WINDOW_TEXT && IS_AVI)
		SetWindowTextW(self->shown, params->lpstrText);
	return 0;
}

static MCIERROR signal(film *self, DWORD_PTR flags, const MCI_DGV_SIGNAL_PARMS *params)
{
	DWORD at = film_position(self), every = 0;
	if (flags & MCI_DGV_SIGNAL_CANCEL) {
		self->signals = FALSE;
		return 0;
	}
	if (!params)
		return MCIERR_NULL_PARAMETER_BLOCK;
	if (flags & MCI_DGV_SIGNAL_AT && !to_units(self, params->dwPosition, &at))
		return MCIERR_OUTOFRANGE;
	if (flags & MCI_DGV_SIGNAL_EVERY && (!to_units(self, params->dwPeriod, &every) || !every))
		return MCIERR_OUTOFRANGE;
	self->signalled = (HWND)params->dwCallback;
	self->signal_at = at;
	self->signal_every = every;
	self->signal_user = flags & MCI_DGV_SIGNAL_USERVAL ? params->dwUserParm : 0;
	self->signal_seen = film_position(self);
	self->signals = TRUE;
	return 0;
}

/* ---- all of them ---- */

static MCIERROR carry_out(film *self, UINT message, DWORD_PTR flags, void *params)
{
	switch (message) {
	case MCI_GETDEVCAPS: return capability(flags, params);
	case MCI_INFO: return information(self, flags, params);
	case MCI_BREAK: return 0;
	case MCI_CLOSE_DRIVER:
		film_halt(self, MCI_NOTIFY_ABORTED);
		return 0;
	case MCI_CONFIGURE: return IS_AVI ? 0 : MCIERR_UNRECOGNIZED_COMMAND;
	}
	/* What is left is asked of a film. */
	if (!self->graph)
		return MCIERR_FILENAME_REQUIRED;
	switch (message) {
	case MCI_PLAY: return play(self, flags, params);
	case MCI_STOP:
		film_halt(self, MCI_NOTIFY_ABORTED);
		return 0;
	case MCI_PAUSE:
		if (self->mode != MCI_MODE_PAUSE) {
			if (self->mode == MCI_MODE_STOP) {
				self->until = self->length;
				self->from = self->position;
				film_cue(self);
			}
			film_pause(self, TRUE);
		}
		return 0;
	case MCI_RESUME:
		if (self->mode == MCI_MODE_PAUSE)
			film_pause(self, FALSE);
		return 0;
	case MCI_SEEK: return seek(self, flags, params);
	case MCI_STEP: return step(self, flags, params);
	case MCI_CUE: {
		DWORD to;
		if (flags & MCI_DGV_CUE_INPUT)
			return MCIERR_UNSUPPORTED_FUNCTION;
		if (flags & MCI_TO) {
			if (!params || !to_units(self, ((const MCI_DGV_CUE_PARMS *)params)->dwTo, &to))
				return params ? MCIERR_OUTOFRANGE : MCIERR_NULL_PARAMETER_BLOCK;
			film_seek(self, to);
		} else {
			film_cue(self);
		}
		return 0;
	}
	case MCI_STATUS: return status(self, flags, params);
	case MCI_SET: return set(self, flags, params);
	case MCI_SETAUDIO: return set_sound(self, flags, params);
	case MCI_SETVIDEO: return set_picture(self, flags);
	case MCI_WHERE: return where(self, flags, params);
	case MCI_PUT: return put(self, flags, params);
	case MCI_WINDOW: return window(self, flags, params);
	case MCI_UPDATE:
		film_draw(self, flags & MCI_DGV_UPDATE_HDC && params ? ((const MCI_DGV_UPDATE_PARMS *)params)->hDC : NULL);
		return 0;
	case MCI_REALIZE: return 0;
	case MCI_SIGNAL: return signal(self, flags, params);
	default: return MCIERR_UNSUPPORTED_FUNCTION;
	}
}

MCIERROR film_command(film *self, UINT message, DWORD_PTR flags, void *params)
{
	const MCIERROR result = carry_out(self, message, flags, params);
	/* A play tells when it is over; a signal keeps the window for itself. */
	if (!result && flags & MCI_NOTIFY && params && message != MCI_PLAY && message != MCI_SIGNAL && message != MCI_CLOSE_DRIVER)
		mciDriverNotify((HWND)((const MCI_GENERIC_PARMS *)params)->dwCallback, self->id, MCI_NOTIFY_SUCCESSFUL);
	return result;
}

static MCIERROR open_element(film *self, DWORD_PTR flags, const MCI_DGV_OPEN_PARMSW *params)
{
	const WCHAR *const path = flags & MCI_OPEN_ELEMENT && params ? params->lpstrElementName : NULL;
	const HWND parent = flags & MCI_DGV_OPEN_PARENT ? params->hWndParent : NULL;
	if (flags & MCI_OPEN_ELEMENT_ID)
		return MCIERR_UNSUPPORTED_FUNCTION;
	const MCIERROR result = film_open(self, path && *path ? path : NULL, parent, flags & MCI_DGV_OPEN_WS ? params->dwStyle : WS_OVERLAPPEDWINDOW);
	if (!result && flags & MCI_NOTIFY)
		mciDriverNotify((HWND)params->dwCallback, self->id, MCI_NOTIFY_SUCCESSFUL);
	return result;
}

__declspec(dllexport) LRESULT WINAPI DriverProc(DWORD_PTR id, HDRVR driver, UINT message, LPARAM first, LPARAM second)
{
	film *const self = (film *)id;
	switch (message) {
	case DRV_LOAD:
	case DRV_FREE:
	case DRV_ENABLE:
	case DRV_DISABLE:
		return 1;
	case DRV_OPEN: {
		MCI_OPEN_DRIVER_PARMS *const about = (MCI_OPEN_DRIVER_PARMS *)second;
		film *const made = LocalAlloc(LPTR, sizeof *made);
		if (made && about) {
			made->id = about->wDeviceID;
			about->wCustomCommandTable = MCI_NO_COMMAND_TABLE;
			about->wType = MCI_DEVTYPE_DIGITAL_VIDEO;
		}
		return (LRESULT)made;
	}
	case DRV_CLOSE:
		if (self) {
			film_close(self);
			LocalFree(self);
		}
		return 1;
	case DRV_QUERYCONFIGURE:
	case DRV_CONFIGURE:
		return 0;
	case MCI_OPEN_DRIVER:
		return self ? open_element(self, (DWORD_PTR)first, (const MCI_DGV_OPEN_PARMSW *)second) : MCIERR_INVALID_DEVICE_ID;
	case MCI_CLOSE_DRIVER: {
		if (!self)
			return MCIERR_INVALID_DEVICE_ID;
		const MCIDEVICEID was = self->id;
		if (self->control)
			film_send(self, MCI_CLOSE_DRIVER, 0, NULL);
		film_close(self);
		self->id = was;
		if (first & MCI_NOTIFY && second)
			mciDriverNotify((HWND)((const MCI_GENERIC_PARMS *)second)->dwCallback, was, MCI_NOTIFY_SUCCESSFUL);
		return 0;
	}
	}
	if (message >= DRV_MCI_FIRST && message <= DRV_MCI_LAST)
		return self ? film_send(self, message, (DWORD_PTR)first, (void *)second) : MCIERR_INVALID_DEVICE_ID;
	return DefDriverProc(id, driver, message, first, second);
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(module);
	return TRUE;
}
