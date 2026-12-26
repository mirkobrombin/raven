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

static HRESULT WINAPI property_get_Value(property *self, VARIANT *out)
{
	const HRESULT status = (VariantInit(out), IWbemClassObject_Get(self->real, self->name, 0, out, NULL, NULL));
	return SUCCEEDED(status) ? to_script(out, self->of) : tell(status);
}

static HRESULT WINAPI property_put_Value(property *self, VARIANT *value)
{
	VARIANT kept;
	HRESULT status = from_script(value, &kept);
	if (SUCCEEDED(status))
		status = IWbemClassObject_Put(self->real, self->name, 0, &kept, 0);
	VariantClear(&kept);
	return tell(status);
}

static HRESULT WINAPI property_get_Name(property *self, BSTR *out) { return give_text(out, self->name); }

static HRESULT WINAPI property_get_IsLocal(property *self, VARIANT_BOOL *out)
{
	LONG flavor = 0;
	const HRESULT status = IWbemClassObject_Get(self->real, self->name, 0, NULL, NULL, &flavor);
	flag(out, (flavor & WBEM_FLAVOR_MASK_ORIGIN) == WBEM_FLAVOR_ORIGIN_LOCAL);
	return tell(status);
}

static HRESULT WINAPI property_get_Origin(property *self, BSTR *out)
{
	*out = NULL;
	return self->system ? give_text(out, L"___SYSTEM") : tell(IWbemClassObject_GetPropertyOrigin(self->real, self->name, out));
}

static CIMTYPE type_of(property *self)
{
	CIMTYPE type = 0;
	IWbemClassObject_Get(self->real, self->name, 0, NULL, &type, NULL);
	return type;
}

static HRESULT WINAPI property_get_CIMType(property *self, LONG *out) { return *out = type_of(self) & ~CIM_FLAG_ARRAY, S_OK; }

static HRESULT WINAPI property_get_Qualifiers(property *self, void *out)
{
	IWbemQualifierSet *set = NULL;
	HRESULT status = IWbemClassObject_GetPropertyQualifierSet(self->real, self->name, &set);
	*(void **)out = NULL;
	if (FAILED(status))
		return tell(status);
	status = qualifiers_new(set, out);
	IWbemQualifierSet_Release(set);
	return status;
}

static HRESULT WINAPI property_get_IsArray(property *self, VARIANT_BOOL *out) { return flag(out, type_of(self) & CIM_FLAG_ARRAY); }

static const void *const property_methods[] = {BASE, property_get_Value, property_put_Value, property_get_Name, property_get_IsLocal, property_get_Origin,
	property_get_CIMType, property_get_Qualifiers, property_get_IsArray};
static const member property_members[] = {{L"Value", 7, GET, "", 'v', 0, DISPID_VALUE}, {L"Value", 8, PUT, "p", 0, 0, DISPID_VALUE}, {L"Name", 9, GET, "", 's', 0, 1},
	{L"IsLocal", 10, GET, "", 'b', 0, 2}, {L"Origin", 11, GET, "", 's', 0, 3}, {L"CIMType", 12, GET, "", 'l', 0, 4}, {L"Qualifiers_", 13, GET, "", 'u', 0, 5},
	{L"IsArray", 14, GET, "", 'b', 0, 6}};

static void property_end(thing *face)
{
	property *const self = (property *)face;
	IWbemClassObject_Release(self->real);
	thing_Release(self->of);
	release_memory(self->name);
}

static const thing_kind property_kind = KIND(SWbemProperty, property_members, property_end, NULL, L"Value");

typedef struct {
	thing base;
	IWbemClassObject *real;
	services *of;
	BOOL system;
} property_set;

static HRESULT WINAPI properties_Item(property_set *self, BSTR name, LONG flags, IDispatch **out)
{
	property *made;
	HRESULT status = !name || (name[0] == '_' && name[1] == '_') != self->system ? WBEM_E_NOT_FOUND : IWbemClassObject_Get(self->real, name, 0, NULL, NULL, NULL);
	*out = NULL;
	if (FAILED(status))
		return tell(status);
	if (!(made = thing_new(sizeof *made, property_methods, &property_kind)))
		return E_OUTOFMEMORY;
	made->real = self->real;
	IWbemClassObject_AddRef(self->real);
	made->of = self->of;
	thing_AddRef(self->of);
	made->name = copy_text(name);
	made->system = self->system;
	*out = (IDispatch *)made;
	return S_OK;
}

static HRESULT property_names(property_set *self, SAFEARRAY **out)
{
	*out = NULL;
	return IWbemClassObject_GetNames(self->real, NULL, WBEM_FLAG_ALWAYS | (self->system ? WBEM_FLAG_SYSTEM_ONLY : WBEM_FLAG_NONSYSTEM_ONLY), NULL, out);
}

static HRESULT WINAPI properties_get_NewEnum(property_set *self, IUnknown **out)
{
	SAFEARRAY *names;
	HRESULT status = property_names(self, &names);
	*out = NULL;
	if (FAILED(status))
		return tell(status);
	status = walk_names(self, names, (void *)properties_Item, out);
	SafeArrayDestroy(names);
	return status;
}

static HRESULT WINAPI properties_get_Count(property_set *self, LONG *out)
{
	SAFEARRAY *names;
	const HRESULT status = property_names(self, &names);
	*out = 0;
	if (FAILED(status))
		return tell(status);
	*out = length_of(names);
	SafeArrayDestroy(names);
	return S_OK;
}

static HRESULT WINAPI properties_Add(property_set *self, BSTR name, LONG type, VARIANT_BOOL array, LONG flags, IDispatch **out)
{
	const HRESULT status = IWbemClassObject_Put(self->real, name, 0, NULL, type | (array ? CIM_FLAG_ARRAY : 0));
	*out = NULL;
	return SUCCEEDED(status) ? properties_Item(self, name, 0, out) : tell(status);
}

static HRESULT WINAPI properties_Remove(property_set *self, BSTR name, LONG flags) { return tell(IWbemClassObject_Delete(self->real, name)); }

static const void *const properties_methods[] = {BASE, properties_get_NewEnum, properties_Item, properties_get_Count, properties_Add, properties_Remove};
static const member properties_members[] = {{L"_NewEnum", 7, GET, "", 'u'}, {L"Item", 8, METHOD, "sl", 'u', 1, DISPID_VALUE}, {L"Count", 9, GET, "", 'l', 0, 1},
	{L"Add", 10, METHOD, "slbl", 'u', 2, 2}, {L"Remove", 11, METHOD, "sl", 0, 1, 3}};

static void properties_end(thing *face)
{
	IWbemClassObject_Release(((property_set *)face)->real);
	thing_Release(((property_set *)face)->of);
}

static const thing_kind properties_kind = KIND(SWbemPropertySet, properties_members, properties_end, NULL, NULL);

HRESULT properties_new(IWbemClassObject *real, services *of, BOOL system, void *out)
{
	property_set *const made = thing_new(sizeof *made, properties_methods, &properties_kind);
	*(void **)out = made;
	if (!made)
		return E_OUTOFMEMORY;
	made->real = real;
	IWbemClassObject_AddRef(real);
	made->of = of;
	thing_AddRef(of);
	made->system = system;
	return S_OK;
}

/* ---- methods ---- */

typedef struct {
	thing base;
	IWbemClassObject *class;
	services *of;
	WCHAR *name;
} method;

static HRESULT WINAPI method_get_Name(method *self, BSTR *out) { return give_text(out, self->name); }
static HRESULT WINAPI method_get_Origin(method *self, BSTR *out) { return *out = NULL, tell(IWbemClassObject_GetMethodOrigin(self->class, self->name, out)); }

static HRESULT method_parameters(method *self, BOOL given, void *out)
{
	IWbemClassObject *in = NULL, *back = NULL, *wanted;
	HRESULT status = IWbemClassObject_GetMethod(self->class, self->name, 0, &in, &back);
	*(void **)out = NULL;
	wanted = given ? back : in;
	/* A method that takes or gives nothing has none. */
	if (SUCCEEDED(status) && wanted)
		status = object_new(wanted, self->of, out);
	if (in)
		IWbemClassObject_Release(in);
	if (back)
		IWbemClassObject_Release(back);
	return tell(status);
}

static HRESULT WINAPI method_get_InParameters(method *self, void *out) { return method_parameters(self, FALSE, out); }
static HRESULT WINAPI method_get_OutParameters(method *self, void *out) { return method_parameters(self, TRUE, out); }

static HRESULT WINAPI method_get_Qualifiers(method *self, void *out)
{
	IWbemQualifierSet *set = NULL;
	HRESULT status = IWbemClassObject_GetMethodQualifierSet(self->class, self->name, &set);
	*(void **)out = NULL;
	if (FAILED(status))
		return tell(status);
	status = qualifiers_new(set, out);
	IWbemQualifierSet_Release(set);
	return status;
}

static const void *const method_methods[] = {BASE, method_get_Name, method_get_Origin, method_get_InParameters, method_get_OutParameters, method_get_Qualifiers};
static const member method_members[] = {{L"Name", 7, GET, "", 's', 0, 1}, {L"Origin", 8, GET, "", 's', 0, 2}, {L"InParameters", 9, GET, "", 'u', 0, 3},
	{L"OutParameters", 10, GET, "", 'u', 0, 4}, {L"Qualifiers_", 11, GET, "", 'u', 0, 5}};

static void method_end(thing *face)
{
	IWbemClassObject_Release(((method *)face)->class);
	thing_Release(((method *)face)->of);
	release_memory(((method *)face)->name);
}

static const thing_kind method_kind = KIND(SWbemMethod, method_members, method_end, NULL, L"Name");

typedef struct {
	thing base;
	IWbemClassObject *class;
	services *of;
} method_set;

static HRESULT method_new(method_set *self, const WCHAR *name, IDispatch **out)
{
	method *const made = thing_new(sizeof *made, method_methods, &method_kind);
	*out = (IDispatch *)made;
	if (!made)
		return E_OUTOFMEMORY;
	made->class = self->class;
	IWbemClassObject_AddRef(self->class);
	made->of = self->of;
	thing_AddRef(self->of);
	made->name = copy_text(name);
	return S_OK;
}

static HRESULT WINAPI methods_Item(method_set *self, BSTR name, LONG flags, IDispatch **out)
{
	IWbemClassObject *in = NULL, *back = NULL;
	const HRESULT status = IWbemClassObject_GetMethod(self->class, name, 0, &in, &back);
	*out = NULL;
	if (in)
		IWbemClassObject_Release(in);
	if (back)
		IWbemClassObject_Release(back);
	return SUCCEEDED(status) ? method_new(self, name, out) : tell(status);
}

/* Counts the methods, and makes the objects for them when there is a place for these. */
static int all_methods(method_set *self, IDispatch **items)
{
	BSTR name;
	int count = 0;
	if (FAILED(IWbemClassObject_BeginMethodEnumeration(self->class, 0)))
		return 0;
	while (IWbemClassObject_NextMethod(self->class, 0, &name, NULL, NULL) == S_OK) {
		if (!items || SUCCEEDED(method_new(self, name, &items[count])))
			++count;
		SysFreeString(name);
	}
	IWbemClassObject_EndMethodEnumeration(self->class);
	return count;
}

static HRESULT WINAPI methods_get_NewEnum(method_set *self, IUnknown **out)
{
	IDispatch **const items = allocate((all_methods(self, NULL) + 1) * sizeof *items);
	*out = NULL;
	return items ? list_objects(items, all_methods(self, items), out) : E_OUTOFMEMORY;
}

static HRESULT WINAPI methods_get_Count(method_set *self, LONG *out) { return *out = all_methods(self, NULL), S_OK; }

static const void *const methods_methods[] = {BASE, methods_get_NewEnum, methods_Item, methods_get_Count};
static const member methods_members[] = {{L"_NewEnum", 7, GET, "", 'u'}, {L"Item", 8, METHOD, "sl", 'u', 1, DISPID_VALUE}, {L"Count", 9, GET, "", 'l', 0, 1}};

static void methods_end(thing *face)
{
	IWbemClassObject_Release(((method_set *)face)->class);
	thing_Release(((method_set *)face)->of);
}

static const thing_kind methods_kind = KIND(SWbemMethodSet, methods_members, methods_end, NULL, NULL);

HRESULT methods_new(IWbemClassObject *real, services *of, void *out)
{
	IWbemClassObject *class;
	method_set *made;
	const HRESULT status = class_of(real, of, &class);
	*(void **)out = NULL;
	if (FAILED(status))
		return tell(status);
	if (!(made = thing_new(sizeof *made, methods_methods, &methods_kind))) {
		IWbemClassObject_Release(class);
		return E_OUTOFMEMORY;
	}
	made->class = class;
	made->of = of;
	thing_AddRef(of);
	*(void **)out = made;
	return S_OK;
}
