/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven qedit component: the object that tells what is in a media file, and takes single pictures out of it. */
#include "qedit.h"
#include "../raven-evr/pixels.h"

typedef struct {
	IMediaDet face;
	LONG references;
	/* The filter that is looked at, and the file it was made for, if any. */
	IBaseFilter *filter;
	BSTR file;
	IGraphBuilder *graph;
	/* The stream that is asked about, and the grabber behind it once pictures are taken. */
	LONG current;
	ISampleGrabber *grabber;
} detector;

/* ---- pins ---- */

/* An output pin of the filter by its place, or how many there are when `out` is NULL. */
static LONG output_of(IBaseFilter *filter, LONG wanted, IPin **out)
{
	IEnumPins *pins;
	IPin *pin;
	LONG count = 0;
	if (!filter || FAILED(IBaseFilter_EnumPins(filter, &pins)))
		return 0;
	while (IEnumPins_Next(pins, 1, &pin, NULL) == S_OK) {
		PIN_DIRECTION direction;
		if (SUCCEEDED(IPin_QueryDirection(pin, &direction)) && direction == PINDIR_OUTPUT && count++ == wanted && out) {
			*out = pin;
			break;
		}
		IPin_Release(pin);
	}
	IEnumPins_Release(pins);
	return count;
}

static HRESULT current_pin(const detector *self, IPin **out)
{
	*out = NULL;
	if (!self->filter)
		return E_INVALIDARG;
	output_of(self->filter, self->current, out);
	return *out ? S_OK : E_INVALIDARG;
}

static HRESULT type_of(const detector *self, AM_MEDIA_TYPE **out)
{
	IEnumMediaTypes *types;
	IPin *pin;
	HRESULT status = current_pin(self, &pin);
	*out = NULL;
	if (FAILED(status))
		return status;
	if (SUCCEEDED(status = IPin_EnumMediaTypes(pin, &types))) {
		status = IEnumMediaTypes_Next(types, 1, out, NULL) == S_OK ? S_OK : VFW_E_NO_TYPES;
		IEnumMediaTypes_Release(types);
	}
	IPin_Release(pin);
	return status;
}

/* ---- the graph ---- */

static void forget(detector *self)
{
	IMediaControl *control;
	if (self->graph && SUCCEEDED(IGraphBuilder_QueryInterface(self->graph, &IID_IMediaControl, (void **)&control))) {
		IMediaControl_Stop(control);
		IMediaControl_Release(control);
	}
	if (self->grabber)
		ISampleGrabber_Release(self->grabber);
	if (self->filter)
		IBaseFilter_Release(self->filter);
	if (self->graph)
		IGraphBuilder_Release(self->graph);
	SysFreeString(self->file);
	self->grabber = NULL;
	self->filter = NULL;
	self->graph = NULL;
	self->file = NULL;
	self->current = 0;
}

static HRESULT make(REFCLSID identity, REFIID iid, void **out) { return CoCreateInstance(identity, NULL, CLSCTX_INPROC_SERVER, iid, out); }
