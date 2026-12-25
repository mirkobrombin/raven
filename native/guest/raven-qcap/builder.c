/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven qcap component: the builder that finds the pins and interfaces around a filter and joins one with a renderer, for sources of film and for
 * cameras alike. The first version of the interface has the same calls with fewer arguments. */
#include "qcap.h"

typedef struct {
	ICaptureGraphBuilder2 face;
	ICaptureGraphBuilder older;
	LONG held;
	/* The class of the first version gives that version alone, and that of the second its own. */
	BOOL first;
	IGraphBuilder *graph;
} builder;

static builder *builder_of(void *face) { return CONTAINING_RECORD(face, builder, face); }
static builder *of_older(void *face) { return CONTAINING_RECORD(face, builder, older); }

/* ---- pins ---- */

/* The category a pin tells of itself. */
static BOOL has_category(IPin *pin, const GUID *wanted)
{
	IKsPropertySet *set = NULL;
	GUID found;
	DWORD size = 0;
	BOOL right = FALSE;
	if (FAILED(IPin_QueryInterface(pin, &IID_IKsPropertySet, (void **)&set)))
		return FALSE;
	if (SUCCEEDED(IKsPropertySet_Get(set, &AMPROPSETID_Pin, AMPROPERTY_PIN_CATEGORY, NULL, 0, &found, sizeof found, &size)) && size == sizeof found)
		right = same(&found, wanted);
	IKsPropertySet_Release(set);
	return right;
}

/* Whether one of the types a pin offers, or the one it is connected with, has this major type. */
static BOOL has_type(IPin *pin, const GUID *wanted)
{
	AM_MEDIA_TYPE now, *type;
	IEnumMediaTypes *types = NULL;
	BOOL right = FALSE;
	if (SUCCEEDED(IPin_ConnectionMediaType(pin, &now))) {
		right = same(&now.majortype, wanted);
		clear_type(&now);
		return right;
	}
	if (FAILED(IPin_EnumMediaTypes(pin, &types)))
		return FALSE;
	while (!right && IEnumMediaTypes_Next(types, 1, &type, NULL) == S_OK) {
		right = same(&type->majortype, wanted);
		delete_type(type);
	}
	IEnumMediaTypes_Release(types);
	return right;
}

static BOOL fits(IPin *pin, PIN_DIRECTION direction, const GUID *category, const GUID *type, BOOL unconnected)
{
	PIN_DIRECTION its;
	IPin *other = NULL;
	if (FAILED(IPin_QueryDirection(pin, &its)) || its != direction)
		return FALSE;
	if (unconnected && SUCCEEDED(IPin_ConnectedTo(pin, &other)) && other) {
		IPin_Release(other);
		return FALSE;
	}
	return (!category || has_category(pin, category)) && (!type || has_type(pin, type));
}

/* The pin of that number among those of a filter that fit. */
static HRESULT pin_of(IBaseFilter *filter, PIN_DIRECTION direction, const GUID *category, const GUID *type, BOOL unconnected, int number, IPin **out)
{
	IEnumPins *pins = NULL;
	IPin *pin;
	HRESULT status = IBaseFilter_EnumPins(filter, &pins);
	*out = NULL;
	if (FAILED(status))
		return status;
	while (!*out && IEnumPins_Next(pins, 1, &pin, NULL) == S_OK) {
		if (fits(pin, direction, category, type, unconnected) && !number--)
			*out = pin;
		else
			IPin_Release(pin);
	}
	IEnumPins_Release(pins);
	return *out ? S_OK : E_FAIL;
}

/* A source is a filter or one of its pins. */
static HRESULT find_pin(IUnknown *source, PIN_DIRECTION direction, const GUID *category, const GUID *type, BOOL unconnected, int number, IPin **out)
{
	IBaseFilter *filter = NULL;
	IPin *pin = NULL;
	*out = NULL;
	if (SUCCEEDED(IUnknown_QueryInterface(source, &IID_IPin, (void **)&pin))) {
		if (!number && fits(pin, direction, category, type, unconnected)) {
			*out = pin;
			return S_OK;
		}
		IPin_Release(pin);
		return E_FAIL;
	}
	HRESULT status = IUnknown_QueryInterface(source, &IID_IBaseFilter, (void **)&filter);
	if (FAILED(status))
		return status;
	status = pin_of(filter, direction, category, type, unconnected, number, out);
	IBaseFilter_Release(filter);
	return status;
}

/* ---- interfaces around a filter ---- */

static HRESULT look(IBaseFilter *filter, const GUID *category, const GUID *type, REFIID iid, void **out, int direction);

/* What lies behind the pins of one side: a pin itself, the pin it is connected with, that one's filter, and so on. */
static HRESULT look_through(IBaseFilter *filter, PIN_DIRECTION direction, const GUID *category, const GUID *type, REFIID iid, void **out)
{
	IPin *pin = NULL;
	for (int number = 0; SUCCEEDED(pin_of(filter, direction, category, type, FALSE, number, &pin)); ++number) {
		IPin *other = NULL;
		PIN_INFO about = {0};
		HRESULT status = IPin_QueryInterface(pin, iid, out);
		if (FAILED(status) && SUCCEEDED(IPin_ConnectedTo(pin, &other)) && other) {
			status = IPin_QueryInterface(other, iid, out);
			if (FAILED(status) && SUCCEEDED(IPin_QueryPinInfo(other, &about)) && about.pFilter) {
				status = look(about.pFilter, NULL, NULL, iid, out, direction);
				IBaseFilter_Release(about.pFilter);
			}
			IPin_Release(other);
		}
		IPin_Release(pin);
		if (SUCCEEDED(status))
			return status;
	}
	return E_FAIL;
}

static HRESULT look(IBaseFilter *filter, const GUID *category, const GUID *type, REFIID iid, void **out, int direction)
{
	if (SUCCEEDED(IBaseFilter_QueryInterface(filter, iid, out)))
		return S_OK;
	return look_through(filter, direction, category, type, iid, out);
}

static HRESULT find_interface(const GUID *category, const GUID *type, IBaseFilter *filter, REFIID iid, void **out)
{
	*out = NULL;
	if (category && same(category, &LOOK_UPSTREAM_ONLY))
		return look(filter, NULL, NULL, iid, out, PINDIR_INPUT);
	if (category && same(category, &LOOK_DOWNSTREAM_ONLY))
		return look(filter, NULL, NULL, iid, out, PINDIR_OUTPUT);
	/* Behind the pins that were asked for first; what lies before the filter has no category. */
	if (SUCCEEDED(look(filter, category, category ? type : NULL, iid, out, PINDIR_OUTPUT)))
		return S_OK;
	return look_through(filter, PINDIR_INPUT, NULL, NULL, iid, out);
}

/* ---- the builder ---- */

static HRESULT WINAPI builder_query(ICaptureGraphBuilder2 *self, REFIID iid, void **out)
{
	builder *const from = builder_of(self);
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, from->first ? &IID_ICaptureGraphBuilder : &IID_ICaptureGraphBuilder2) ? from->first ? (void *)&from->older : (void *)&from->face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&from->held);
	return S_OK;
}
static ULONG WINAPI builder_reference(ICaptureGraphBuilder2 *self) { return InterlockedIncrement(&builder_of(self)->held); }
static ULONG WINAPI builder_release(ICaptureGraphBuilder2 *self)
{
	builder *const gone = builder_of(self);
	const LONG left = InterlockedDecrement(&gone->held);
	if (!left) {
		if (gone->graph)
			IGraphBuilder_Release(gone->graph);
		CoTaskMemFree(gone);
	}
	return left;
}
