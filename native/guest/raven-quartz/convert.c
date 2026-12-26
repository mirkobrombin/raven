/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the filters that change a stream, without what each does to it. */
#include "convert.h"

static converter *converter_of(const pin *self) { return (converter *)self->owner; }

/* ---- the input ---- */

static HRESULT input_refuses(pin *self, const AM_MEDIA_TYPE *type) { return converter_of(self)->how->takes(converter_of(self), type); }
static BOOL input_accepts(pin *self, const AM_MEDIA_TYPE *type) { return input_refuses(self, type) == S_OK; }

static HRESULT input_joined(pin *self)
{
	converter *const mine = converter_of(self);
	return mine->how->joined ? mine->how->joined(mine) : S_OK;
}

static void input_left(pin *self)
{
	converter *const mine = converter_of(self);
	if (mine->how->left)
		mine->how->left(mine);
}

static void finish(converter *self)
{
	if (self->begun && self->how->end)
		self->how->end(self);
	self->begun = FALSE;
}

static HRESULT start(converter *self)
{
	const HRESULT status = self->begun || !self->how->begin ? S_OK : self->how->begin(self);
	self->begun = SUCCEEDED(status);
	return status;
}

static HRESULT input_receive(pin *self, IMediaSample *sample)
{
	converter *const mine = converter_of(self);
	AM_MEDIA_TYPE *changed = NULL;
	HRESULT status;
	if (!output_of(mine)->peer)
		return VFW_E_NOT_CONNECTED;
	EnterCriticalSection(&mine->busy);
	/* The pin has the new type already, but the work was begun with the old one. */
	if (IMediaSample_GetMediaType(sample, &changed) == S_OK) {
		delete_type(changed);
		finish(mine);
		input_left(self);
		input_joined(self);
	}
	if (SUCCEEDED(status = start(mine)))
		status = mine->how->convert(mine, sample);
	LeaveCriticalSection(&mine->busy);
	return status;
}

static HRESULT input_ended(pin *self) { return deliver_end(output_of(converter_of(self))), S_OK; }
static void input_segment(pin *self) { deliver_segment(output_of(converter_of(self)), self->start, self->stop, self->rate); }

static void input_flush(pin *self, BOOL begins)
{
	converter *const mine = converter_of(self);
	deliver_flush(output_of(mine), begins);
	if (begins || !mine->how->forget)
		return;
	EnterCriticalSection(&mine->busy);
	mine->how->forget(mine);
	LeaveCriticalSection(&mine->busy);
}

static const pin_class input_class = {.accepts = input_accepts, .refuses = input_refuses, .joined = input_joined, .left = input_left, .receive = input_receive,
	.ended = input_ended, .flush = input_flush, .segment = input_segment, .passes = TRUE};

/* ---- the output ---- */

static HRESULT output_refuses(pin *self, const AM_MEDIA_TYPE *type)
{
	converter *const mine = converter_of(self);
	return input_of(mine)->peer ? mine->how->gives(mine, type) : VFW_E_TYPE_NOT_ACCEPTED;
}

static BOOL output_accepts(pin *self, const AM_MEDIA_TYPE *type) { return output_refuses(self, type) == S_OK; }

static HRESULT output_offer(pin *self, ULONG index, AM_MEDIA_TYPE *out)
{
	converter *const mine = converter_of(self);
	return input_of(mine)->peer ? mine->how->offer(mine, index, out) : mine->how->offer_alone ? mine->how->offer_alone(mine, index, out) : VFW_S_NO_MORE_ITEMS;
}
