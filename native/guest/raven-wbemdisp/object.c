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
