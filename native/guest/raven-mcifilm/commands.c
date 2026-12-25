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
