/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the filter mapper, which registers the filters of installers and finds the ones that take a kind of media. */
#include "devices.h"
#include "graph.h"
#include <olectl.h>

/* ---- the data of a filter in the registry ---- */

/* How FilterData starts: then come the pins, each with its types and media, and the identifiers those point at. */
typedef struct {
	DWORD version, merit, pins, unused;
} data_head;

typedef struct {
	char mark[4];
	DWORD flags, instances, types, media, category;
} data_pin;

typedef struct {
	char mark[4];
	DWORD unused, major, minor;
} data_type;

enum { HAS_OUTPUT = REG_PINFLAG_B_OUTPUT, SHOWS = REG_PINFLAG_B_RENDERER };

typedef struct {
	const BYTE *bytes;
	DWORD size, at, pins;
} reader;

/* A part of the data that lies inside of it, or NULL. */
static const void *part(const reader *self, DWORD at, DWORD size) { return size <= self->size && at <= self->size - size ? self->bytes + at : NULL; }

static const data_pin *next_pin(reader *self, const data_type **types)
{
	const data_pin *pin;
	if (!self->pins || !(pin = part(self, self->at, sizeof *pin)) || pin->types > self->size / sizeof **types || pin->media > self->size / sizeof(DWORD))
		return NULL;
	--self->pins;
	self->at += sizeof *pin;
	*types = part(self, self->at, pin->types * sizeof **types);
	self->at += pin->types * sizeof **types + pin->media * sizeof(DWORD) + (pin->category ? sizeof(DWORD) : 0);
	return *types || !pin->types ? pin : NULL;
}

static BOOL covers(const GUID *kept, const GUID *wanted, BOOL exact)
{
	return same(kept, wanted) || (!exact && (same(kept, &GUID_NULL) || same(wanted, &GUID_NULL)));
}

/* Whether the pin takes one of the types, which come in pairs. */
static BOOL takes(const reader *self, const data_pin *pin, const data_type *types, const GUID *wanted, DWORD count, BOOL exact)
{
	DWORD index, pair;
	if (!count)
		return TRUE;
	for (index = 0; index < pin->types; ++index) {
		const GUID *const major = part(self, types[index].major, sizeof *major), *const minor = part(self, types[index].minor, sizeof *minor);
		for (pair = 0; major && minor && pair < count; ++pair)
			if (covers(major, wanted + 2 * pair, exact) && covers(minor, wanted + 2 * pair + 1, exact))
				return TRUE;
	}
	return FALSE;
}

typedef struct {
	BOOL exact, needs_input, shows, needs_output;
	DWORD least, inputs, outputs;
	const GUID *input_types, *output_types;
} search;

/* The merit of the filter when it does what is looked for, and 0 when it does not. */
static DWORD judge(const BYTE *bytes, DWORD size, const search *wanted)
{
	reader data = {bytes, size, sizeof(data_head), 0};
	const data_head *const head = part(&data, 0, sizeof *head);
	const data_type *types;
	const data_pin *pin;
	BOOL input = !wanted->needs_input, output = !wanted->needs_output, shows = !wanted->shows;
	if (!head || head->merit < wanted->least)
		return 0;
	data.pins = head->pins;
	while ((pin = next_pin(&data, &types)))
		if (pin->flags & HAS_OUTPUT)
			output |= takes(&data, pin, types, wanted->output_types, wanted->outputs, wanted->exact);
		else if (takes(&data, pin, types, wanted->input_types, wanted->inputs, wanted->exact)) {
			input = TRUE;
			shows |= (pin->flags & SHOWS) != 0;
		}
	return input && output && shows ? max(head->merit, 1) : 0;
}

static DWORD merit_of(IMoniker *moniker, const search *wanted)
{
	VARIANT value;
	void *bytes;
	LONG last;
	DWORD merit = 0;
	if (FAILED(read_value(moniker, L"FilterData", &value)))
		return 0;
	if (value.vt == (VT_ARRAY | VT_UI1) && SUCCEEDED(SafeArrayGetUBound(value.parray, 1, &last)) && SUCCEEDED(SafeArrayAccessData(value.parray, &bytes))) {
		merit = judge(bytes, last + 1, wanted);
		SafeArrayUnaccessData(value.parray);
	}
	VariantClear(&value);
	return merit;
}

/* The filters that were registered and fit, the best first. */
static HRESULT look_for(const search *wanted, IMoniker ***out, ULONG *count)
{
	IMoniker **found;
	DWORD *merits;
	ULONG all, index, at, kept = 0;
	const HRESULT status = gather(&CLSID_LegacyAmFilterCategory, &found, &all);
	*count = 0;
	if (FAILED(status))
		return status;
	if (!(merits = LocalAlloc(LPTR, (all + 1) * sizeof *merits)))
		all = 0;
	for (index = 0; index < all; ++index) {
		IMoniker *const one = found[index];
		const DWORD merit = merit_of(one, wanted);
		if (!merit) {
			IMoniker_Release(one);
			continue;
		}
		for (at = kept++; at && merits[at - 1] < merit; --at) {
			merits[at] = merits[at - 1];
			found[at] = found[at - 1];
		}
		merits[at] = merit;
		found[at] = one;
	}
	LocalFree(merits);
	*out = found;
	*count = kept;
	return S_OK;
}

HRESULT registered_filter(const AM_MEDIA_TYPE *type, ULONG index, CLSID *out)
{
	const GUID pair[] = {type->majortype, type->subtype};
	const search wanted = {.needs_input = TRUE, .inputs = 1, .input_types = pair, .least = MERIT_DO_NOT_USE + 1};
	IMoniker **found;
	ULONG count, at;
	VARIANT value;
	HRESULT status = look_for(&wanted, &found, &count);
	if (FAILED(status))
		return status;
	status = S_FALSE;
	if (index < count) {
		*out = GUID_NULL;
		if (SUCCEEDED(read_value(found[index], L"CLSID", &value)) && value.vt == VT_BSTR)
			CLSIDFromString(value.bstrVal, out);
		VariantClear(&value);
		status = S_OK;
	}
	for (at = 0; at < count; ++at)
		IMoniker_Release(found[at]);
	LocalFree(found);
	return status;
}

/* ---- writing the data ---- */

/* Both versions of the description of a pin, as one. */
typedef struct {
	DWORD flags, instances, types, media;
	const REGPINTYPES *type;
	const REGPINMEDIUM *medium;
	const CLSID *category;
} pin_about;

static pin_about about_pin(const REGFILTER2 *filter, ULONG index)
{
	if (filter->dwVersion == 1) {
		const REGFILTERPINS *const pin = &filter->rgPins[index];
		const DWORD flags = (pin->bRendered ? REG_PINFLAG_B_RENDERER : 0) | (pin->bOutput ? REG_PINFLAG_B_OUTPUT : 0) |
			(pin->bZero ? REG_PINFLAG_B_ZERO : 0) | (pin->bMany ? REG_PINFLAG_B_MANY : 0);
		return (pin_about){flags, pin->bMany ? 0 : 1, pin->nMediaTypes, 0, pin->lpMediaType, NULL, NULL};
	} else {
		const REGFILTERPINS2 *const pin = &filter->rgPins2[index];
		return (pin_about){pin->dwFlags, pin->cInstances, pin->nMediaTypes, pin->nMediums, pin->lpMediaType, pin->lpMedium, pin->clsPinCategory};
	}
}
