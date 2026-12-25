/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wbemdisp component: the properties, qualifiers and methods of a class or an instance as sets of objects. */
#include "wbemdisp.h"

/* Makes the walk of a set from the names it has. */
static HRESULT walk_names(void *self, SAFEARRAY *names, HRESULT (WINAPI *item)(void *self, BSTR name, LONG flags, IDispatch **out), IUnknown **out)
{
	LONG low = 0, high = -1, at;
	IDispatch **items;
	int count = 0;
	SafeArrayGetLBound(names, 1, &low);
	SafeArrayGetUBound(names, 1, &high);
	if (!(items = allocate((high - low + 2) * sizeof *items)))
		return E_OUTOFMEMORY;
	for (at = low; at <= high; ++at) {
		BSTR name = NULL;
		if (SUCCEEDED(SafeArrayGetElement(names, &at, &name)) && SUCCEEDED(item(self, name, 0, &items[count])))
			++count;
		SysFreeString(name);
	}
	return list_objects(items, count, out);
}

static LONG length_of(SAFEARRAY *names)
{
	LONG low = 0, high = -1;
	SafeArrayGetLBound(names, 1, &low);
	SafeArrayGetUBound(names, 1, &high);
	return high - low + 1;
}

/* ---- qualifiers ---- */

typedef struct {
	thing base;
	IWbemQualifierSet *of;
	WCHAR *name;
} qualifier;

static LONG flavor_of(qualifier *self)
{
	LONG flavor = 0;
	IWbemQualifierSet_Get(self->of, self->name, 0, NULL, &flavor);
	return flavor;
}

static HRESULT set_flavor(qualifier *self, LONG bit, BOOL on)
{
	VARIANT value;
	LONG flavor = 0;
	HRESULT status;
	VariantInit(&value);
	if (SUCCEEDED(status = IWbemQualifierSet_Get(self->of, self->name, 0, &value, &flavor)))
		status = IWbemQualifierSet_Put(self->of, self->name, &value, on ? flavor | bit : flavor & ~bit);
	VariantClear(&value);
	return tell(status);
}

static HRESULT WINAPI qualifier_get_Value(qualifier *self, VARIANT *out)
{
	const HRESULT status = (VariantInit(out), IWbemQualifierSet_Get(self->of, self->name, 0, out, NULL));
	return SUCCEEDED(status) ? to_script(out, NULL) : tell(status);
}

static HRESULT WINAPI qualifier_put_Value(qualifier *self, VARIANT *value)
{
	VARIANT kept;
	HRESULT status = from_script(value, &kept);
	if (SUCCEEDED(status))
		status = IWbemQualifierSet_Put(self->of, self->name, &kept, flavor_of(self));
	VariantClear(&kept);
	return tell(status);
}

static HRESULT flag(VARIANT_BOOL *out, BOOL value) { return *out = value ? VARIANT_TRUE : VARIANT_FALSE, S_OK; }
static HRESULT WINAPI qualifier_get_Name(qualifier *self, BSTR *out) { return give_text(out, self->name); }
static HRESULT WINAPI qualifier_get_IsLocal(qualifier *self, VARIANT_BOOL *out) { return flag(out, !(flavor_of(self) & WBEM_FLAVOR_ORIGIN_PROPAGATED)); }
static HRESULT WINAPI qualifier_get_ToSubclass(qualifier *self, VARIANT_BOOL *out) { return flag(out, flavor_of(self) & WBEM_FLAVOR_FLAG_PROPAGATE_TO_DERIVED_CLASS); }
static HRESULT WINAPI qualifier_put_ToSubclass(qualifier *self, VARIANT_BOOL on) { return set_flavor(self, WBEM_FLAVOR_FLAG_PROPAGATE_TO_DERIVED_CLASS, on); }
static HRESULT WINAPI qualifier_get_ToInstance(qualifier *self, VARIANT_BOOL *out) { return flag(out, flavor_of(self) & WBEM_FLAVOR_FLAG_PROPAGATE_TO_INSTANCE); }
static HRESULT WINAPI qualifier_put_ToInstance(qualifier *self, VARIANT_BOOL on) { return set_flavor(self, WBEM_FLAVOR_FLAG_PROPAGATE_TO_INSTANCE, on); }
static HRESULT WINAPI qualifier_get_IsOverridable(qualifier *self, VARIANT_BOOL *out) { return flag(out, !(flavor_of(self) & WBEM_FLAVOR_NOT_OVERRIDABLE)); }
static HRESULT WINAPI qualifier_put_IsOverridable(qualifier *self, VARIANT_BOOL on) { return set_flavor(self, WBEM_FLAVOR_NOT_OVERRIDABLE, !on); }
static HRESULT WINAPI qualifier_get_IsAmended(qualifier *self, VARIANT_BOOL *out) { return flag(out, flavor_of(self) & WBEM_FLAVOR_AMENDED); }

static const void *const qualifier_methods[] = {BASE, qualifier_get_Value, qualifier_put_Value, qualifier_get_Name, qualifier_get_IsLocal, qualifier_get_ToSubclass,
	qualifier_put_ToSubclass, qualifier_get_ToInstance, qualifier_put_ToInstance, qualifier_get_IsOverridable, qualifier_put_IsOverridable, qualifier_get_IsAmended};
static const member qualifier_members[] = {{L"Value", 7, GET, "", 'v', 0, DISPID_VALUE}, {L"Value", 8, PUT, "p", 0, 0, DISPID_VALUE}, {L"Name", 9, GET, "", 's', 0, 1},
	{L"IsLocal", 10, GET, "", 'b', 0, 2}, {L"PropagatesToSubclass", 11, GET, "", 'b', 0, 3}, {L"PropagatesToSubclass", 12, PUT, "b", 0, 0, 3},
	{L"PropagatesToInstance", 13, GET, "", 'b', 0, 4}, {L"PropagatesToInstance", 14, PUT, "b", 0, 0, 4}, {L"IsOverridable", 15, GET, "", 'b', 0, 5},
	{L"IsOverridable", 16, PUT, "b", 0, 0, 5}, {L"IsAmended", 17, GET, "", 'b', 0, 6}};
