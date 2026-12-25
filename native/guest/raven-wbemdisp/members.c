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

static void qualifier_end(thing *face)
{
	IWbemQualifierSet_Release(((qualifier *)face)->of);
	release_memory(((qualifier *)face)->name);
}

static const thing_kind qualifier_kind = KIND(SWbemQualifier, qualifier_members, qualifier_end, NULL, L"Value");

typedef struct {
	thing base;
	IWbemQualifierSet *real;
} qualifier_set;

static HRESULT WINAPI qualifiers_Item(qualifier_set *self, BSTR name, LONG flags, IDispatch **out)
{
	qualifier *made;
	HRESULT status = IWbemQualifierSet_Get(self->real, name, 0, NULL, NULL);
	*out = NULL;
	if (FAILED(status))
		return tell(status);
	if (!(made = thing_new(sizeof *made, qualifier_methods, &qualifier_kind)))
		return E_OUTOFMEMORY;
	made->of = self->real;
	IWbemQualifierSet_AddRef(self->real);
	made->name = copy_text(name);
	*out = (IDispatch *)made;
	return S_OK;
}

static HRESULT WINAPI qualifiers_get_NewEnum(qualifier_set *self, IUnknown **out)
{
	SAFEARRAY *names = NULL;
	HRESULT status = IWbemQualifierSet_GetNames(self->real, 0, &names);
	*out = NULL;
	if (FAILED(status))
		return tell(status);
	status = walk_names(self, names, (void *)qualifiers_Item, out);
	SafeArrayDestroy(names);
	return status;
}

static HRESULT WINAPI qualifiers_get_Count(qualifier_set *self, LONG *out)
{
	SAFEARRAY *names = NULL;
	const HRESULT status = IWbemQualifierSet_GetNames(self->real, 0, &names);
	*out = 0;
	if (FAILED(status))
		return tell(status);
	*out = length_of(names);
	SafeArrayDestroy(names);
	return S_OK;
}

static HRESULT WINAPI qualifiers_Add(qualifier_set *self, BSTR name, VARIANT *value, VARIANT_BOOL to_subclass, VARIANT_BOOL to_instance, VARIANT_BOOL overridable,
	LONG flags, IDispatch **out)
{
	VARIANT kept;
	HRESULT status = from_script(value, &kept);
	*out = NULL;
	if (SUCCEEDED(status))
		status = IWbemQualifierSet_Put(self->real, name, &kept, (to_subclass ? WBEM_FLAVOR_FLAG_PROPAGATE_TO_DERIVED_CLASS : 0) |
			(to_instance ? WBEM_FLAVOR_FLAG_PROPAGATE_TO_INSTANCE : 0) | (overridable ? 0 : WBEM_FLAVOR_NOT_OVERRIDABLE));
	VariantClear(&kept);
	return SUCCEEDED(status) ? qualifiers_Item(self, name, 0, out) : tell(status);
}

static HRESULT WINAPI qualifiers_Remove(qualifier_set *self, BSTR name, LONG flags) { return tell(IWbemQualifierSet_Delete(self->real, name)); }

static const void *const qualifiers_methods[] = {BASE, qualifiers_get_NewEnum, qualifiers_Item, qualifiers_get_Count, qualifiers_Add, qualifiers_Remove};
static const member qualifiers_members[] = {{L"_NewEnum", 7, GET, "", 'u'}, {L"Item", 8, METHOD, "sl", 'u', 1, DISPID_VALUE}, {L"Count", 9, GET, "", 'l', 0, 1},
	{L"Add", 10, METHOD, "spoool", 'u', 4, 2}, {L"Remove", 11, METHOD, "sl", 0, 1, 3}};

static void qualifiers_end(thing *face) { IWbemQualifierSet_Release(((qualifier_set *)face)->real); }

static const thing_kind qualifiers_kind = KIND(SWbemQualifierSet, qualifiers_members, qualifiers_end, NULL, NULL);

HRESULT qualifiers_new(IWbemQualifierSet *real, void *out)
{
	qualifier_set *const made = thing_new(sizeof *made, qualifiers_methods, &qualifiers_kind);
	*(void **)out = made;
	if (!made)
		return E_OUTOFMEMORY;
	made->real = real;
	IWbemQualifierSet_AddRef(real);
	return S_OK;
}

/* ---- properties ---- */

typedef struct {
	thing base;
	IWbemClassObject *real;
	services *of;
	WCHAR *name;
	BOOL system;
} property;
