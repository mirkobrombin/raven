/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Windows.Globalization.GeographicRegion: a region of the runtime's table (native/nt/geo_regions.inc), made for the user's home region
 * or by its two-letter or three-letter ISO 3166 code or its three-digit UN M.49 number. Its best code is the two-letter one, and it
 * has one currency. Raven's locale data is English, so the region's native name is its English one. */
#include "object.h"
#include "../raven-winrt/winrt.h"

static const IID iid_region = {0x01e9a621, 0x4a64, 0x4ed9, {0x95, 0x4f, 0x9e, 0xde, 0xb0, 0x7b, 0xd9, 0x03}};
static const IID iid_region_factory = {0x53425270, 0x77b4, 0x426b, {0x85, 0x9f, 0x81, 0xe1, 0x9d, 0x51, 0x25, 0x46}};
static const IID iid_region_statics = {0x29e28974, 0x7ad9, 0x4ef4, {0x87, 0x99, 0xb3, 0xb4, 0x4f, 0xad, 0xec, 0x08}};

struct geo_region {
	const WCHAR *two, *three, *number, *name, *currency, *symbol;
};
#define GEO_REGION(two, three, number, name, currency, symbol, id) {L##two, L##three, L##number, L##name, L##currency, L##symbol},
static const struct geo_region geo_regions[] = {
#include "../../nt/geo_regions.inc"
};
#undef GEO_REGION

/* A region by any of its codes, the letters in either case. */
static const struct geo_region *find_region(const WCHAR *code, UINT32 length)
{
	for (size_t index = 0; index < ARRAYSIZE(geo_regions); ++index) {
		const struct geo_region *region = &geo_regions[index];
		if (CompareStringOrdinal(code, (int)length, region->two, -1, TRUE) == CSTR_EQUAL ||
			CompareStringOrdinal(code, (int)length, region->three, -1, TRUE) == CSTR_EQUAL ||
			CompareStringOrdinal(code, (int)length, region->number, -1, FALSE) == CSTR_EQUAL)
			return region;
	}
	return NULL;
}

struct region {
	struct object base;
	const struct geo_region *region;
};

static const struct geo_region *region_of(void *iface) { return ((struct region *)owner(iface))->region; }

static HRESULT text(const WCHAR *value, HSTRING *out)
{
	if (!out)
		return E_POINTER;
	return WindowsCreateString(value, (UINT32)lstrlenW(value), out);
}

static HRESULT WINAPI region_two(void *iface, HSTRING *out) { return text(region_of(iface)->two, out); }
static HRESULT WINAPI region_three(void *iface, HSTRING *out) { return text(region_of(iface)->three, out); }
static HRESULT WINAPI region_number(void *iface, HSTRING *out) { return text(region_of(iface)->number, out); }
static HRESULT WINAPI region_name(void *iface, HSTRING *out) { return text(region_of(iface)->name, out); }

static HRESULT WINAPI region_currencies(void *iface, void **out)
{
	HSTRING_HEADER header;
	HSTRING currency;
	const WCHAR *code = region_of(iface)->currency;
	if (!out)
		return E_POINTER;
	*out = NULL;
	HRESULT hr = WindowsCreateStringReference(code, (UINT32)lstrlenW(code), &header, &currency);
	if (FAILED(hr))
		return hr;
	IInspectable *items[] = {(IInspectable *)currency};
	return winrt_items(&string_list, items, 1, FALSE, out);
}

TABLE(region_table, 0, INSPECTABLE, (const void *)region_two, (const void *)region_two, (const void *)region_three,
	(const void *)region_number, (const void *)region_name, (const void *)region_name, (const void *)region_currencies);
static const struct face_iid region_iids[] = {{&iid_region, 0}, {NULL, 0}};
/* A region points into the table and owns nothing more. */
static void destroy_region(struct object *base) {}
static const struct kind region_kind = {"GeographicRegion", L"Windows.Globalization.GeographicRegion", region_iids, destroy_region};

static HRESULT make_region(const struct geo_region *found, void **out)
{
	static const void *const *const tables[] = {region_table.slots};
	struct region *self = make(sizeof *self, &region_kind, tables, 1);
	if (!self)
		return E_OUTOFMEMORY;
	self->region = found;
	*out = face_of(&self->base, 0);
	return S_OK;
}

/* The user's home region, which Raven always has in its table. */
static HRESULT WINAPI region_activate(void *iface, IInspectable **out)
{
	WCHAR code[LOCALE_NAME_MAX_LENGTH];
	const struct geo_region *found;
	if (!out)
		return E_POINTER;
	*out = NULL;
	const int length = GetUserDefaultGeoName(code, ARRAYSIZE(code));
	if (length <= 1 || !(found = find_region(code, (UINT32)length - 1)))
		return E_UNEXPECTED;
	return make_region(found, (void **)out);
}

static HRESULT WINAPI region_create(void *iface, HSTRING code, void **out)
{
	UINT32 length = 0;
	const struct geo_region *found;
	if (!out)
		return E_POINTER;
	*out = NULL;
	const WCHAR *raw = WindowsGetStringRawBuffer(code, &length);
	if (!length || !(found = find_region(raw, length)))
		return E_INVALIDARG;
	return make_region(found, out);
}

static HRESULT WINAPI region_supported(void *iface, HSTRING code, boolean *out)
{
	UINT32 length = 0;
	const WCHAR *raw = WindowsGetStringRawBuffer(code, &length);
	return answer_flag(out, length && find_region(raw, length));
}

TABLE(region_class_table, 0, INSPECTABLE, (const void *)region_activate);
TABLE(region_factory_table, 1, INSPECTABLE, (const void *)region_create);
TABLE(region_statics_table, 2, INSPECTABLE, (const void *)region_supported);
static const struct face_iid region_class_iids[] = {{&iid_factory, 0}, {&iid_region_factory, 1}, {&iid_region_statics, 2}, {NULL, 0}};
static const struct kind region_class_kind = {"GeographicRegion", L"Windows.Globalization.GeographicRegion", region_class_iids, NULL};
struct object geographic_region_class = {{region_class_table.slots, region_factory_table.slots, region_statics_table.slots},
	&region_class_kind, 1};
