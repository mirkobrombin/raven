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
