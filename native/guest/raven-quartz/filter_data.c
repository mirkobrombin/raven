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

/* Puts something behind the other pool entries, unless it is there, and gives its place. */
static DWORD pool(BYTE *bytes, DWORD start, DWORD *end, const void *one, DWORD size)
{
	DWORD at;
	for (at = start; at + size <= *end; at += sizeof(DWORD))
		if (!memcmp(bytes + at, one, size))
			return at;
	memcpy(bytes + *end, one, size);
	at = *end;
	*end += size;
	return at;
}

HRESULT pack_filter(const REGFILTER2 *filter, BYTE **out, DWORD *size)
{
	DWORD index, inner, at = sizeof(data_head), room = sizeof(data_head), start, end;
	BYTE *bytes;
	for (index = 0; index < filter->cPins; ++index) {
		const pin_about pin = about_pin(filter, index);
		at += sizeof(data_pin) + pin.types * sizeof(data_type) + (pin.media + !!pin.category) * sizeof(DWORD);
		room += pin.types * 2 * sizeof(GUID) + pin.media * sizeof(REGPINMEDIUM) + sizeof(GUID);
	}
	if (!(*out = bytes = LocalAlloc(LPTR, at + room)))
		return E_OUTOFMEMORY;
	*(data_head *)bytes = (data_head){2, filter->dwMerit, filter->cPins, 0};
	start = end = at;
	at = sizeof(data_head);
	for (index = 0; index < filter->cPins; ++index) {
		const pin_about pin = about_pin(filter, index);
		*(data_pin *)(bytes + at) = (data_pin){{'0' + index % 10, 'p', 'i', '3'}, pin.flags, pin.instances, pin.types, pin.media, pin.category != NULL};
		at += sizeof(data_pin);
		for (inner = 0; inner < pin.types; ++inner, at += sizeof(data_type)) {
			const GUID *const major = pin.type[inner].clsMajorType ? pin.type[inner].clsMajorType : &GUID_NULL;
			const GUID *const minor = pin.type[inner].clsMinorType ? pin.type[inner].clsMinorType : &GUID_NULL;
			const DWORD major_at = pool(bytes, start, &end, major, sizeof *major);
			*(data_type *)(bytes + at) = (data_type){{'0' + inner % 10, 't', 'y', '3'}, 0, major_at, pool(bytes, start, &end, minor, sizeof *minor)};
		}
		for (inner = 0; inner < pin.media; ++inner, at += sizeof(DWORD))
			*(DWORD *)(bytes + at) = pool(bytes, start, &end, &pin.medium[inner], sizeof *pin.medium);
		if (pin.category) {
			*(DWORD *)(bytes + at) = pool(bytes, start, &end, pin.category, sizeof *pin.category);
			at += sizeof(DWORD);
		}
	}
	*size = end;
	return S_OK;
}

/* ---- filters of the older interface ---- */

static DWORD number_of(HKEY key, const WCHAR *name)
{
	DWORD value = 0, size = sizeof value;
	return RegGetValueW(key, NULL, name, RRF_RT_REG_DWORD, NULL, &value, &size) ? 0 : value;
}

static DWORD inner_keys(HKEY key)
{
	DWORD count = 0;
	return RegQueryInfoKeyW(key, NULL, NULL, NULL, &count, NULL, NULL, NULL, NULL, NULL, NULL, NULL) ? 0 : count;
}

/* An inner key by its place, and its name when that is an identifier. */
static HKEY inner_key(HKEY key, DWORD index, GUID *id)
{
	WCHAR name[256];
	DWORD length = ARRAYSIZE(name);
	HKEY inner = NULL;
	if (RegEnumKeyExW(key, index, name, &length, NULL, NULL, NULL, NULL) || (id && FAILED(CLSIDFromString(name, id))) || RegOpenKeyExW(key, name, 0, KEY_READ, &inner))
		return NULL;
	return inner;
}

/* The pairs of identifiers under a pin, the inner key naming the subtype; only counted without room for them. */
static DWORD types_of(HKEY pin, REGPINTYPES *out, GUID *ids)
{
	DWORD count = 0;
	HKEY types;
	if (RegOpenKeyExW(pin, L"Types", 0, KEY_READ, &types))
		return 0;
	for (DWORD at = 0; at < inner_keys(types); ++at) {
		GUID major, minor;
		const HKEY one = inner_key(types, at, &major);
		if (!one)
			continue;
		for (DWORD index = 0; index < inner_keys(one); ++index) {
			const HKEY last = inner_key(one, index, &minor);
			if (!last)
				continue;
			RegCloseKey(last);
			if (out) {
				ids[2 * count] = major;
				ids[2 * count + 1] = minor;
				out[count] = (REGPINTYPES){&ids[2 * count], &ids[2 * count + 1]};
			}
			++count;
		}
		RegCloseKey(one);
	}
	RegCloseKey(types);
	return count;
}

static REGFILTERPINS2 pin_of(HKEY key)
{
	REGFILTERPINS2 pin = {.dwFlags = (number_of(key, L"Direction") ? REG_PINFLAG_B_OUTPUT : 0) | (number_of(key, L"IsRendered") ? REG_PINFLAG_B_RENDERER : 0) |
		(number_of(key, L"AllowedZero") ? REG_PINFLAG_B_ZERO : 0) | (number_of(key, L"AllowedMany") ? REG_PINFLAG_B_MANY : 0)};
	const DWORD count = types_of(key, NULL, NULL);
	REGPINTYPES *const types = count ? LocalAlloc(LPTR, count * (sizeof *types + 2 * sizeof(GUID))) : NULL;
	if (types) {
		pin.lpMediaType = types;
		pin.nMediaTypes = min(types_of(key, types, (GUID *)(types + count)), count);
	}
	return pin;
}

HRESULT pack_older_filter(const WCHAR *class, BYTE **out, DWORD *size)
{
	REGFILTER2 filter = {.dwVersion = 2};
	REGFILTERPINS2 *pins;
	HKEY key, all;
	const HRESULT status = registry_result(RegOpenKeyExW(HKEY_CLASSES_ROOT, class, 0, KEY_READ, &key));
	if (FAILED(status))
		return status;
	filter.dwMerit = number_of(key, L"Merit");
	if (RegOpenKeyExW(key, L"Pins", 0, KEY_READ, &all))
		all = NULL;
	const DWORD count = all ? inner_keys(all) : 0;
	if ((pins = LocalAlloc(LPTR, (count + 1) * sizeof *pins)))
		for (DWORD at = 0; at < count; ++at) {
			const HKEY one = inner_key(all, at, NULL);
			if (!one)
				continue;
			pins[filter.cPins2++] = pin_of(one);
			RegCloseKey(one);
		}
	if (all)
		RegCloseKey(all);
	RegCloseKey(key);
	if (!pins)
		return E_OUTOFMEMORY;
	filter.rgPins2 = pins;
	const HRESULT packed = pack_filter(&filter, out, size);
	for (DWORD at = 0; at < filter.cPins2; ++at)
		LocalFree((void *)pins[at].lpMediaType);
	LocalFree(pins);
	return packed;
}
