/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: reading and writing what the registry keeps about a filter. */
#include "filter_data.h"
#include "devices.h"

/* ---- reading ---- */

const data_pin *next_pin(reader *self, const data_type **types)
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

HRESULT unpack_filter(const BYTE *bytes, DWORD size, REGFILTER2 **out)
{
	reader data = {bytes, size, sizeof(data_head), 0};
	const data_head *const head = part(&data, 0, sizeof *head);
	const data_type *types;
	const data_pin *pin;
	SIZE_T pins = 0, kinds = 0, media = 0, categories = 0;
	REGFILTER2 *made;
	*out = NULL;
	if (!head || head->version != 2)
		return E_FAIL;
	for (data.pins = head->pins; (pin = next_pin(&data, &types)); ++pins) {
		kinds += pin->types;
		media += pin->media;
		categories += pin->category != 0;
	}
	if (pins != head->pins)
		return E_FAIL;
	const SIZE_T whole = sizeof *made + pins * sizeof(REGFILTERPINS2) + kinds * (sizeof(REGPINTYPES) + 2 * sizeof(GUID)) + media * sizeof(REGPINMEDIUM) + categories * sizeof(GUID);
	if (!(made = CoTaskMemAlloc(whole)))
		return E_OUTOFMEMORY;
	memset(made, 0, whole);
	REGFILTERPINS2 *const own_pins = (REGFILTERPINS2 *)(made + 1);
	REGPINTYPES *own_types = (REGPINTYPES *)(own_pins + pins);
	GUID *own_ids = (GUID *)(own_types + kinds);
	REGPINMEDIUM *own_media = (REGPINMEDIUM *)(own_ids + 2 * kinds + categories);
	*made = (REGFILTER2){.dwVersion = 2, .dwMerit = head->merit, .cPins2 = (ULONG)pins, .rgPins2 = own_pins};
	data = (reader){bytes, size, sizeof(data_head), head->pins};
	for (SIZE_T at = 0; (pin = next_pin(&data, &types)); ++at) {
		const DWORD *const places = (const DWORD *)(types + pin->types);
		REGFILTERPINS2 *const own = own_pins + at;
		*own = (REGFILTERPINS2){.dwFlags = pin->flags, .cInstances = pin->instances, .nMediaTypes = pin->types, .lpMediaType = own_types, .nMediums = pin->media, .lpMedium = own_media};
		for (DWORD index = 0; index < pin->types; ++index, ++own_types) {
			const GUID *const major = part(&data, types[index].major, sizeof *major), *const minor = part(&data, types[index].minor, sizeof *minor);
			own_types->clsMajorType = own_ids;
			*own_ids++ = major ? *major : GUID_NULL;
			own_types->clsMinorType = own_ids;
			*own_ids++ = minor ? *minor : GUID_NULL;
		}
		for (DWORD index = 0; index < pin->media; ++index, ++own_media) {
			const REGPINMEDIUM *const medium = part(&data, places[index], sizeof *medium);
			if (medium)
				*own_media = *medium;
		}
		if (pin->category) {
			const GUID *const category = part(&data, places[pin->media], sizeof *category);
			own->clsPinCategory = own_ids;
			*own_ids++ = category ? *category : GUID_NULL;
		}
	}
	*out = made;
	return S_OK;
}

/* ---- writing ---- */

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
