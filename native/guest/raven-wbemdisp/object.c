/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wbemdisp component: a class or an instance as an object of scripts, whose properties and methods are members by their own names. */
#include "wbemdisp.h"

/* A name of the class that a script has asked for, by its place and more than any fixed member's number. */
enum { OWN_IDS = 0x1000000 };

typedef struct {
	WCHAR *name;
	BOOL method;
} own_name;

typedef struct {
	thing base;
	services *of;
	IWbemClassObject *real;
	IDispatch *security;
	own_name *names;
	int count;
} object;

IWbemClassObject *object_behind(IUnknown *any)
{
	IWbemClassObject *found = NULL;
	return SUCCEEDED(IUnknown_QueryInterface(any, &IID_IWbemClassObject, (void **)&found)) ? found : NULL;
}

BSTR path_text(IWbemClassObject *real, BOOL whole)
{
	VARIANT value;
	VariantInit(&value);
	if (FAILED(IWbemClassObject_Get(real, whole ? L"__PATH" : L"__RELPATH", 0, &value, NULL, NULL)) || V_VT(&value) != VT_BSTR) {
		VariantClear(&value);
		return NULL;
	}
	return V_BSTR(&value);
}

HRESULT class_of(IWbemClassObject *real, services *of, IWbemClassObject **out)
{
	VARIANT genus, name;
	HRESULT status = S_OK;
	*out = NULL;
	VariantInit(&genus);
	VariantInit(&name);
	IWbemClassObject_Get(real, L"__GENUS", 0, &genus, NULL, NULL);
	if (V_VT(&genus) == VT_I4 && V_I4(&genus) == WBEM_GENUS_CLASS) {
		*out = real;
		IWbemClassObject_AddRef(real);
	} else if (SUCCEEDED(status = IWbemClassObject_Get(real, L"__CLASS", 0, &name, NULL, NULL))) {
		status = V_VT(&name) == VT_BSTR ? IWbemServices_GetObject(of->real, V_BSTR(&name), 0, NULL, out, NULL) : WBEM_E_INVALID_CLASS;
	}
	VariantClear(&genus);
	VariantClear(&name);
	return status;
}

/* ---- the fixed members ---- */

static HRESULT WINAPI object_Put(object *self, LONG flags, IDispatch *values, void *out)
{
	IDispatch *const face = (IDispatch *)self;
	ISWbemServicesEx *const to = (ISWbemServicesEx *)self->of;
	return ISWbemServicesEx_Put(to, (ISWbemObjectEx *)face, flags, values, out);
}

static HRESULT WINAPI object_PutAsync(object *self, IDispatch *sink, LONG flags, IDispatch *values, IDispatch *context)
{
	IDispatch *path = NULL;
	const HRESULT status = object_Put(self, flags, values, &path);
	if (path) {
		sink_path(sink, path, context);
		IDispatch_Release(path);
	}
	return sink_done(sink, status, context);
}

static HRESULT WINAPI object_Delete(object *self, LONG flags, IDispatch *values)
{
	const BSTR path = path_text(self->real, FALSE);
	const HRESULT status = path ? ISWbemServices_Delete((ISWbemServices *)self->of, path, flags, values) : tell(WBEM_E_INVALID_OBJECT_PATH);
	SysFreeString(path);
	return status;
}

static HRESULT WINAPI object_DeleteAsync(object *self, IDispatch *sink, LONG flags, IDispatch *values, IDispatch *context)
{
	return sink_done(sink, object_Delete(self, flags, values), context);
}

static BSTR class_name(object *self)
{
	VARIANT name;
	VariantInit(&name);
	IWbemClassObject_Get(self->real, L"__CLASS", 0, &name, NULL, NULL);
	return V_VT(&name) == VT_BSTR ? V_BSTR(&name) : NULL;
}

static HRESULT WINAPI object_Instances(object *self, LONG flags, IDispatch *values, void *out)
{
	const BSTR name = class_name(self);
	const HRESULT status = set_instances(self->of, name, flags, out);
	SysFreeString(name);
	return status;
}

static HRESULT WINAPI object_InstancesAsync(object *self, IDispatch *sink, LONG flags, IDispatch *values, IDispatch *context)
{
	IDispatch *set;
	const HRESULT status = object_Instances(self, flags, values, &set);
	return sink_list(sink, status, set, context);
}

static HRESULT WINAPI object_Subclasses(object *self, LONG flags, IDispatch *values, void *out)
{
	const BSTR name = class_name(self);
	const HRESULT status = set_classes(self->of, name, flags, out);
	SysFreeString(name);
	return status;
}

static HRESULT WINAPI object_SubclassesAsync(object *self, IDispatch *sink, LONG flags, IDispatch *values, IDispatch *context)
{
	IDispatch *set;
	const HRESULT status = object_Subclasses(self, flags, values, &set);
	return sink_list(sink, status, set, context);
}

static HRESULT WINAPI object_Associators(object *self, BSTR tie, BSTR result, BSTR result_role, BSTR role, VARIANT_BOOL classes, VARIANT_BOOL schema, BSTR tie_qualifier,
	BSTR qualifier, LONG flags, IDispatch *values, void *out)
{
	const BSTR path = path_text(self->real, FALSE);
	WCHAR *const text = ties_query(path, FALSE, tie, result, result_role, role, classes, schema, tie_qualifier, qualifier);
	const HRESULT status = set_query(self->of, text, flags, out);
	release_memory(text);
	SysFreeString(path);
	return status;
}

static HRESULT WINAPI object_AssociatorsAsync(object *self, IDispatch *sink, BSTR tie, BSTR result, BSTR result_role, BSTR role, VARIANT_BOOL classes, VARIANT_BOOL schema,
	BSTR tie_qualifier, BSTR qualifier, LONG flags, IDispatch *values, IDispatch *context)
{
	IDispatch *set;
	const HRESULT status = object_Associators(self, tie, result, result_role, role, classes, schema, tie_qualifier, qualifier, flags, values, &set);
	return sink_list(sink, status, set, context);
}

static HRESULT WINAPI object_References(object *self, BSTR result, BSTR role, VARIANT_BOOL classes, VARIANT_BOOL schema, BSTR qualifier, LONG flags, IDispatch *values,
	void *out)
{
	const BSTR path = path_text(self->real, FALSE);
	WCHAR *const text = ties_query(path, TRUE, NULL, result, NULL, role, classes, schema, NULL, qualifier);
	const HRESULT status = set_query(self->of, text, flags, out);
	release_memory(text);
	SysFreeString(path);
	return status;
}

static HRESULT WINAPI object_ReferencesAsync(object *self, IDispatch *sink, BSTR result, BSTR role, VARIANT_BOOL classes, VARIANT_BOOL schema, BSTR qualifier, LONG flags,
	IDispatch *values, IDispatch *context)
{
	IDispatch *set;
	const HRESULT status = object_References(self, result, role, classes, schema, qualifier, flags, values, &set);
	return sink_list(sink, status, set, context);
}

static HRESULT WINAPI object_ExecMethod(object *self, BSTR method, IDispatch *parameters, LONG flags, IDispatch *values, void *out)
{
	const BSTR path = path_text(self->real, FALSE);
	const HRESULT status = run_method(self->of, path, method, parameters, flags, out);
	SysFreeString(path);
	return status;
}

static HRESULT WINAPI object_ExecMethodAsync(object *self, IDispatch *sink, BSTR method, IDispatch *parameters, LONG flags, IDispatch *values, IDispatch *context)
{
	IDispatch *result;
	const HRESULT status = object_ExecMethod(self, method, parameters, flags, values, &result);
	if (result) {
		sink_object(sink, result, context);
		IDispatch_Release(result);
	}
	return sink_done(sink, status, context);
}

/* Gives an object the instrumentation has just made. */
static HRESULT pass_on(object *self, HRESULT status, IWbemClassObject *made, void *out)
{
	*(void **)out = NULL;
	if (SUCCEEDED(status))
		status = object_new(made, self->of, out);
	if (made)
		IWbemClassObject_Release(made);
	return tell(status);
}

static HRESULT WINAPI object_Clone(object *self, void *out)
{
	IWbemClassObject *made = NULL;
	const HRESULT status = IWbemClassObject_Clone(self->real, &made);
	return pass_on(self, status, made, out);
}

static HRESULT WINAPI object_GetObjectText(object *self, LONG flags, BSTR *out) { return *out = NULL, tell(IWbemClassObject_GetObjectText(self->real, 0, out)); }

static HRESULT WINAPI object_SpawnDerivedClass(object *self, LONG flags, void *out)
{
	IWbemClassObject *made = NULL;
	const HRESULT status = IWbemClassObject_SpawnDerivedClass(self->real, 0, &made);
	return pass_on(self, status, made, out);
}

static HRESULT WINAPI object_SpawnInstance(object *self, LONG flags, void *out)
{
	IWbemClassObject *made = NULL;
	const HRESULT status = IWbemClassObject_SpawnInstance(self->real, 0, &made);
	return pass_on(self, status, made, out);
}

static HRESULT WINAPI object_CompareTo(object *self, IDispatch *other, LONG flags, VARIANT_BOOL *out)
{
	IWbemClassObject *const real = other ? object_behind((IUnknown *)other) : NULL;
	HRESULT status;
	*out = VARIANT_FALSE;
	if (!real)
		return tell(WBEM_E_INVALID_PARAMETER);
	status = IWbemClassObject_CompareTo(self->real, flags, real);
	*out = status == WBEM_S_SAME ? VARIANT_TRUE : VARIANT_FALSE;
	IWbemClassObject_Release(real);
	return FAILED(status) ? tell(status) : S_OK;
}

static HRESULT WINAPI object_get_Qualifiers(object *self, void *out)
{
	IWbemQualifierSet *set = NULL;
	HRESULT status = IWbemClassObject_GetQualifierSet(self->real, &set);
	*(void **)out = NULL;
	if (FAILED(status))
		return tell(status);
	status = qualifiers_new(set, out);
	IWbemQualifierSet_Release(set);
	return status;
}

static HRESULT WINAPI object_get_Properties(object *self, void *out) { return properties_new(self->real, self->of, FALSE, out); }
static HRESULT WINAPI object_get_Methods(object *self, void *out) { return methods_new(self->real, self->of, out); }

static HRESULT WINAPI object_get_Derivation(object *self, VARIANT *out)
{
	HRESULT status;
	VariantInit(out);
	status = IWbemClassObject_Get(self->real, L"__DERIVATION", 0, out, NULL, NULL);
	return SUCCEEDED(status) ? to_script(out, self->of) : tell(status);
}

static HRESULT WINAPI object_get_Path(object *self, void *out)
{
	BSTR path = path_text(self->real, TRUE);
	HRESULT status;
	/* An instance that has no key yet is known by its class. */
	if (!path)
		path = class_name(self);
	status = path_new(path, out);
	SysFreeString(path);
	return status;
}

static HRESULT WINAPI object_get_Security(object *self, void *out) { return security_of(&self->security, out); }

static HRESULT WINAPI object_Refresh(object *self, LONG flags, IDispatch *values)
{
	const BSTR path = path_text(self->real, FALSE);
	IWbemClassObject *made = NULL;
	const HRESULT status = path ? IWbemServices_GetObject(self->of->real, path, 0, NULL, &made, NULL) : WBEM_E_INVALID_OBJECT_PATH;
	SysFreeString(path);
	if (FAILED(status))
		return tell(status);
	IWbemClassObject_Release(self->real);
	self->real = made;
	return S_OK;
}
