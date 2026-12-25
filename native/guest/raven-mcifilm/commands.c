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
