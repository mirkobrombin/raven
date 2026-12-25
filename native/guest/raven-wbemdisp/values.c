/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wbemdisp component: values between scripts and the instrumentation, and the sets of named values that scripts pass along. */
#include "wbemdisp.h"

/* Scripts take arrays of variants and objects of their own kind. */
HRESULT to_script(VARIANT *value, services *of)
{
	VARTYPE inner;
	SAFEARRAY *from, *made;
	LONG low = 0, high = -1, at;
	HRESULT status = S_OK;
	if (V_VT(value) == VT_UNKNOWN) {
		IWbemClassObject *const real = V_UNKNOWN(value) ? object_behind(V_UNKNOWN(value)) : NULL;
		void *object;
		if (!real)
			return S_OK;
		status = object_new(real, of, &object);
		IWbemClassObject_Release(real);
		if (SUCCEEDED(status)) {
			VariantClear(value);
			V_VT(value) = VT_DISPATCH;
			V_DISPATCH(value) = object;
		}
		return status;
	}
	inner = V_VT(value) & VT_TYPEMASK;
	if (!(V_VT(value) & VT_ARRAY) || inner == VT_VARIANT || !(from = V_ARRAY(value)))
		return S_OK;
	SafeArrayGetLBound(from, 1, &low);
	SafeArrayGetUBound(from, 1, &high);
	if (!(made = SafeArrayCreateVector(VT_VARIANT, low, (ULONG)(high - low + 1))))
		return E_OUTOFMEMORY;
	for (at = low; SUCCEEDED(status) && at <= high; ++at) {
		VARIANT one;
		VariantInit(&one);
		if (SUCCEEDED(status = SafeArrayGetElement(from, &at, &one.byref))) {
			V_VT(&one) = inner;
			if (SUCCEEDED(status = to_script(&one, of)))
				status = SafeArrayPutElement(made, &at, &one);
			VariantClear(&one);
		}
	}
	if (FAILED(status)) {
		SafeArrayDestroy(made);
		return status;
	}
	VariantClear(value);
	V_VT(value) = VT_ARRAY | VT_VARIANT;
	V_ARRAY(value) = made;
	return S_OK;
}

/* The kind all of an array's values are of, or text when they differ. */
static VARTYPE common_kind(SAFEARRAY *from, LONG low, LONG high)
{
	VARTYPE found = VT_EMPTY;
	LONG at;
	for (at = low; at <= high; ++at) {
		VARIANT one;
		VARTYPE kind;
		VariantInit(&one);
		if (FAILED(SafeArrayGetElement(from, &at, &one)))
			continue;
		kind = V_VT(&one) == VT_I2 ? VT_I4 : V_VT(&one) == VT_DISPATCH ? VT_UNKNOWN : V_VT(&one);
		VariantClear(&one);
		found = found == VT_EMPTY || found == kind ? kind : (found == VT_I4 && kind == VT_R8) || (found == VT_R8 && kind == VT_I4) ? VT_R8 : VT_BSTR;
	}
	return found == VT_EMPTY || found == VT_NULL ? VT_BSTR : found;
}

HRESULT from_script(const VARIANT *value, VARIANT *out)
{
	SAFEARRAY *from, *made;
	LONG low = 0, high = -1, at;
	VARTYPE kind;
	HRESULT status = S_OK;
	VariantInit(out);
	while (V_VT(value) == (VT_BYREF | VT_VARIANT))
		value = V_VARIANTREF(value);
	if (V_VT(value) == VT_EMPTY || (V_VT(value) == VT_ERROR && V_ERROR(value) == DISP_E_PARAMNOTFOUND)) {
		V_VT(out) = VT_NULL;
		return S_OK;
	}
	if (V_VT(value) == VT_DISPATCH || V_VT(value) == VT_UNKNOWN) {
		if (!V_UNKNOWN(value))
			return V_VT(out) = VT_NULL, S_OK;
		V_UNKNOWN(out) = (IUnknown *)object_behind(V_UNKNOWN(value));
		if (!V_UNKNOWN(out))
			return tell(WBEM_E_TYPE_MISMATCH);
		V_VT(out) = VT_UNKNOWN;
		return S_OK;
	}
	if (V_VT(value) != (VT_ARRAY | VT_VARIANT) && V_VT(value) != (VT_BYREF | VT_ARRAY | VT_VARIANT))
		return VariantCopyInd(out, (VARIANT *)value);
	from = V_VT(value) & VT_BYREF ? *V_ARRAYREF(value) : V_ARRAY(value);
	if (!from || SafeArrayGetDim(from) != 1)
		return tell(WBEM_E_TYPE_MISMATCH);
	SafeArrayGetLBound(from, 1, &low);
	SafeArrayGetUBound(from, 1, &high);
	kind = common_kind(from, low, high);
	if (!(made = SafeArrayCreateVector(kind, 0, (ULONG)(high - low + 1))))
		return E_OUTOFMEMORY;
	for (at = low; SUCCEEDED(status) && at <= high; ++at) {
		VARIANT one, plain;
		LONG to = at - low;
		VariantInit(&one);
		VariantInit(&plain);
		if (SUCCEEDED(status = SafeArrayGetElement(from, &at, &one)) && SUCCEEDED(status = from_script(&one, &plain)) &&
			(V_VT(&plain) == kind || SUCCEEDED(status = VariantChangeType(&plain, &plain, 0, kind))))
			status = SafeArrayPutElement(made, &to, kind == VT_BSTR || kind == VT_UNKNOWN ? V_BYREF(&plain) : (void *)&V_BYREF(&plain));
		VariantClear(&one);
		VariantClear(&plain);
	}
	if (FAILED(status)) {
		SafeArrayDestroy(made);
		return status;
	}
	V_VT(out) = VT_ARRAY | kind;
	V_ARRAY(out) = made;
	return S_OK;
}

/* ---- a named value ---- */

typedef struct {
	thing base;
	WCHAR *name;
	VARIANT value;
} named_value;

static HRESULT WINAPI value_get_Value(named_value *self, VARIANT *out) { return VariantInit(out), VariantCopy(out, &self->value); }
static HRESULT WINAPI value_put_Value(named_value *self, VARIANT *value) { return VariantCopyInd(&self->value, value); }
static HRESULT WINAPI value_get_Name(named_value *self, BSTR *out) { return give_text(out, self->name); }

static const void *const value_methods[] = {BASE, value_get_Value, value_put_Value, value_get_Name};
static const member value_members[] = {{L"Value", 7, GET, "", 'v', 0, DISPID_VALUE}, {L"Value", 8, PUT, "p", 0, 0, DISPID_VALUE}, {L"Name", 9, GET, "", 's', 0, 1}};

static void value_end(thing *face)
{
	release_memory(((named_value *)face)->name);
	VariantClear(&((named_value *)face)->value);
}

static const thing_kind value_kind = KIND(SWbemNamedValue, value_members, value_end, NULL, L"Value");

HRESULT value_new(const WCHAR *name, const VARIANT *value, IDispatch **out)
{
	named_value *const made = thing_new(sizeof *made, value_methods, &value_kind);
	*out = (IDispatch *)made;
	if (!made)
		return E_OUTOFMEMORY;
	made->name = copy_text(name);
	return value ? VariantCopyInd(&made->value, (VARIANT *)value) : S_OK;
}

/* ---- a set of them ---- */

typedef struct {
	thing base;
	named_value **items;
	int count;
} value_set;

static int set_find(const value_set *self, const WCHAR *name)
{
	int index;
	for (index = 0; index < self->count; ++index)
		if (name && !lstrcmpiW(self->items[index]->name, name))
			return index;
	return -1;
}

static HRESULT WINAPI set_get_NewEnum(value_set *self, IUnknown **out)
{
	IDispatch **const items = allocate((self->count + 1) * sizeof *items);
	int index;
	if (!items)
		return E_OUTOFMEMORY;
	for (index = 0; index < self->count; ++index) {
		items[index] = (IDispatch *)self->items[index];
		thing_AddRef(items[index]);
	}
	return list_objects(items, self->count, out);
}

static HRESULT WINAPI set_Item(value_set *self, BSTR name, LONG flags, named_value **out)
{
	const int at = set_find(self, name);
	*out = at < 0 ? NULL : self->items[at];
	if (!*out)
		return tell(WBEM_E_NOT_FOUND);
	thing_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI set_get_Count(value_set *self, LONG *out) { return *out = self->count, S_OK; }

static HRESULT WINAPI set_Add(value_set *self, BSTR name, VARIANT *value, LONG flags, named_value **out)
{
	int at = set_find(self, name);
	*out = NULL;
	if (!name || !*name)
		return tell(WBEM_E_INVALID_PARAMETER);
	if (at < 0) {
		named_value **const grown = allocate((self->count + 1) * sizeof *grown);
		IDispatch *made = NULL;
		if (!grown || FAILED(value_new(name, NULL, &made))) {
			release_memory(grown);
			return E_OUTOFMEMORY;
		}
		CopyMemory(grown, self->items, self->count * sizeof *grown);
		release_memory(self->items);
		self->items = grown;
		self->items[at = self->count++] = (named_value *)made;
	}
	*out = self->items[at];
	thing_AddRef(*out);
	return VariantCopyInd(&self->items[at]->value, value);
}

static HRESULT WINAPI set_Remove(value_set *self, BSTR name, LONG flags)
{
	const int at = set_find(self, name);
	if (at < 0)
		return tell(WBEM_E_NOT_FOUND);
	thing_Release(self->items[at]);
	--self->count;
	MoveMemory(self->items + at, self->items + at + 1, (self->count - at) * sizeof *self->items);
	return S_OK;
}

static HRESULT WINAPI set_Clone(value_set *self, IDispatch **out)
{
	HRESULT status = value_set_create(out);
	int index;
	for (index = 0; SUCCEEDED(status) && index < self->count; ++index)
		status = value_set_add(*out, self->items[index]->name, &self->items[index]->value);
	return status;
}

static HRESULT WINAPI set_DeleteAll(value_set *self)
{
	while (self->count)
		thing_Release(self->items[--self->count]);
	return S_OK;
}

static const void *const set_methods[] = {BASE, set_get_NewEnum, set_Item, set_get_Count, set_Add, set_Remove, set_Clone, set_DeleteAll};
static const member set_members[] = {{L"_NewEnum", 7, GET, "", 'u'}, {L"Item", 8, METHOD, "sl", 'u', 1, DISPID_VALUE}, {L"Count", 9, GET, "", 'l', 0, 1},
	{L"Add", 10, METHOD, "spl", 'u', 1, 2}, {L"Remove", 11, METHOD, "sl", 0, 1, 3}, {L"Clone", 12, METHOD, "", 'u', 0, 4}, {L"DeleteAll", 13, METHOD, "", 0, 0, 5}};

static void set_end(thing *face)
{
	set_DeleteAll((value_set *)face);
	release_memory(((value_set *)face)->items);
}

static const thing_kind set_kind = KIND(SWbemNamedValueSet, set_members, set_end, NULL, NULL);

HRESULT value_set_create(IDispatch **out) { return finish(thing_new(sizeof(value_set), set_methods, &set_kind), out); }

HRESULT value_set_add(IDispatch *set, const WCHAR *name, const VARIANT *value)
{
	named_value *made = NULL;
	const BSTR text = SysAllocString(name);
	const HRESULT status = set_Add((value_set *)set, text, (VARIANT *)value, 0, &made);
	SysFreeString(text);
	if (made)
		thing_Release(made);
	return status;
}
