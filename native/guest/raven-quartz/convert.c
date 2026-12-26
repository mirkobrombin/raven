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

static void output_buffers(pin *self, ALLOCATOR_PROPERTIES *wanted)
{
	converter *const mine = converter_of(self);
	const LONG size = max(mine->how->room(mine), 1);
	wanted->cBuffers = max(wanted->cBuffers, 1);
	wanted->cbBuffer = max(wanted->cbBuffer, size);
}

static HRESULT output_query(pin *self, REFIID iid, void **out)
{
	converter *const mine = converter_of(self);
	if (same(iid, &IID_IMediaSeeking) || same(iid, &IID_IMediaPosition))
		return mine->seeking ? IUnknown_QueryInterface(mine->seeking, iid, out) : E_NOINTERFACE;
	return mine->how->query_output ? mine->how->query_output(mine, iid, out) : E_NOINTERFACE;
}

static const pin_class output_class = {.accepts = output_accepts, .refuses = output_refuses, .offer = output_offer, .buffers = output_buffers, .query = output_query};
static const pin_class keeping_output_class = {.accepts = output_accepts, .refuses = output_refuses, .offer = output_offer, .buffers = output_buffers, .query = output_query,
	.keeps = TRUE};

HRESULT take_output(converter *self, IMediaSample **out)
{
	pin *const output = output_of(self);
	AM_MEDIA_TYPE *changed = NULL;
	HRESULT status = take_buffer(output, out);
	if (FAILED(status) || IMediaSample_GetMediaType(*out, &changed) != S_OK)
		return status;
	/* Who shows the samples asks for another type through the buffer it gives. */
	if (SUCCEEDED(status = self->how->gives(self, changed))) {
		finish(self);
		clear_type(&output->type);
		output->type = *changed;
		CoTaskMemFree(changed);
		status = start(self);
	} else
		delete_type(changed);
	if (FAILED(status)) {
		IMediaSample_Release(*out);
		*out = NULL;
	}
	return status;
}

/* ---- the filter ---- */

static HRESULT converter_pause(filter *self)
{
	converter *const mine = (converter *)self;
	pin *const output = output_of(mine);
	HRESULT status = S_OK;
	input_of(mine)->ended = FALSE;
	if (!input_of(mine)->peer || !output->peer)
		return S_OK;
	EnterCriticalSection(&mine->busy);
	if (SUCCEEDED(status = start(mine)) && output->allocator)
		status = IMemAllocator_Commit(output->allocator);
	LeaveCriticalSection(&mine->busy);
	return status;
}

static HRESULT converter_stop(filter *self)
{
	converter *const mine = (converter *)self;
	/* Whoever waits for a buffer goes on now. */
	if (output_of(mine)->allocator)
		IMemAllocator_Decommit(output_of(mine)->allocator);
	EnterCriticalSection(&mine->busy);
	finish(mine);
	if (mine->how->forget)
		mine->how->forget(mine);
	LeaveCriticalSection(&mine->busy);
	return S_OK;
}

static HRESULT converter_query(filter *self, REFIID iid, void **out)
{
	converter *const mine = (converter *)self;
	return mine->how->query ? mine->how->query(mine, iid, out) : E_NOINTERFACE;
}

static void converter_destroy(filter *self)
{
	converter *const mine = (converter *)self;
	finish(mine);
	if (mine->how->destroy)
		mine->how->destroy(mine);
	if (mine->seeking)
		IUnknown_Release(mine->seeking);
	DeleteCriticalSection(&mine->busy);
}

static const filter_class converter_class = {.pause = converter_pause, .stop = converter_stop, .query = converter_query, .destroy = converter_destroy};

converter *make_converter(SIZE_T size, REFCLSID identity, IUnknown *outer, const conversion *how)
{
	converter *const made = (converter *)make_filter(size, identity, outer, &converter_class);
	pin *input, *output;
	if (!made)
		return NULL;
	made->how = how;
	InitializeCriticalSection(&made->busy);
	input = add_pin(&made->filter, sizeof *input, PINDIR_INPUT, how->input_name, &input_class);
	output = input ? add_pin(&made->filter, sizeof *output, PINDIR_OUTPUT, how->output_name, how->keeps ? &keeping_output_class : &output_class) : NULL;
	if (!output || FAILED(make_pass_through((IUnknown *)&output->face, &input->face, &made->seeking))) {
		release_filter(&made->filter);
		return NULL;
	}
	input->id = L"In";
	output->id = L"Out";
	return made;
}

/* ---- types of pictures ---- */

HRESULT picture_type(const AM_MEDIA_TYPE *like, const BITMAPINFOHEADER *header, const GUID *subtype, const void *behind, ULONG size, AM_MEDIA_TYPE *out)
{
	const VIDEOINFOHEADER *const from = (const VIDEOINFOHEADER *)like->pbFormat;
	VIDEOINFOHEADER *const made = CoTaskMemAlloc(sizeof *made + size);
	if (!made)
		return E_OUTOFMEMORY;
	*made = *from;
	made->bmiHeader = *header;
	memcpy(made + 1, behind, size);
	*out = (AM_MEDIA_TYPE){.majortype = MEDIATYPE_Video, .subtype = *subtype, .bFixedSizeSamples = TRUE, .lSampleSize = header->biSizeImage,
		.formattype = FORMAT_VideoInfo, .cbFormat = sizeof *made + size, .pbFormat = (BYTE *)made};
	return S_OK;
}
