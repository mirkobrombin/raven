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

HRESULT object_refresh(IDispatch *face) { return object_Refresh((object *)face, 0, NULL); }

static HRESULT WINAPI object_get_SystemProperties(object *self, void *out) { return properties_new(self->real, self->of, TRUE, out); }
/* The forms in XML are not made. */
static HRESULT WINAPI object_GetText(object *self, LONG format, LONG flags, IDispatch *values, BSTR *out) { return *out = NULL, tell(WBEM_E_NOT_SUPPORTED); }
static HRESULT WINAPI object_SetFromText(object *self, BSTR text, LONG format, LONG flags, IDispatch *values) { return tell(WBEM_E_NOT_SUPPORTED); }

static const member object_members[] = {{L"Put_", 7, METHOD, "lu", 'u', 2, 1}, {L"PutAsync_", 8, METHOD, "uluu", 0, 3, 2}, {L"Delete_", 9, METHOD, "lu", 0, 2, 3},
	{L"DeleteAsync_", 10, METHOD, "uluu", 0, 3, 4}, {L"Instances_", 11, METHOD, "lu", 'u', 2, 5}, {L"InstancesAsync_", 12, METHOD, "uluu", 0, 3, 6},
	{L"Subclasses_", 13, METHOD, "lu", 'u', 2, 7}, {L"SubclassesAsync_", 14, METHOD, "uluu", 0, 3, 8}, {L"Associators_", 15, METHOD, "ssssbbsslu", 'u', 10, 9},
	{L"AssociatorsAsync_", 16, METHOD, "ussssbbssluu", 0, 11, 10}, {L"References_", 17, METHOD, "ssbbslu", 'u', 7, 11},
	{L"ReferencesAsync_", 18, METHOD, "ussbbsluu", 0, 8, 12}, {L"ExecMethod_", 19, METHOD, "sulu", 'u', 3, 13}, {L"ExecMethodAsync_", 20, METHOD, "usuluu", 0, 4, 14},
	{L"Clone_", 21, METHOD, "", 'u', 0, 15}, {L"GetObjectText_", 22, METHOD, "l", 's', 1, 16}, {L"SpawnDerivedClass_", 23, METHOD, "l", 'u', 1, 17},
	{L"SpawnInstance_", 24, METHOD, "l", 'u', 1, 18}, {L"CompareTo_", 25, METHOD, "ul", 'b', 1, 19}, {L"Qualifiers_", 26, GET, "", 'u', 0, 20},
	{L"Properties_", 27, GET, "", 'u', 0, 21}, {L"Methods_", 28, GET, "", 'u', 0, 22}, {L"Derivation_", 29, GET, "", 'v', 0, 23}, {L"Path_", 30, GET, "", 'u', 0, 24},
	{L"Security_", 31, GET, "", 'u', 0, 25}, {L"Refresh_", 32, METHOD, "lu", 0, 2, 26}, {L"SystemProperties_", 33, GET, "", 'u', 0, 27},
	{L"GetText_", 34, METHOD, "llu", 's', 2, 28}, {L"SetFromText_", 35, METHOD, "sllu", 0, 2, 29}};

/* ---- members by the names of the class ---- */

static BOOL has_method(object *self, const WCHAR *name)
{
	IWbemClassObject *class = NULL, *in = NULL, *out = NULL;
	BOOL found = FALSE;
	if (SUCCEEDED(class_of(self->real, self->of, &class))) {
		found = SUCCEEDED(IWbemClassObject_GetMethod(class, name, 0, &in, &out));
		if (in)
			IWbemClassObject_Release(in);
		if (out)
			IWbemClassObject_Release(out);
		IWbemClassObject_Release(class);
	}
	return found;
}

static HRESULT WINAPI object_GetIDsOfNames(object *self, REFIID riid, LPOLESTR *names, UINT count, LCID locale, DISPID *ids)
{
	HRESULT status = thing_GetIDsOfNames(self, riid, names, count, locale, ids);
	own_name *grown;
	BOOL method = FALSE;
	int index;
	if (SUCCEEDED(status) || !count || ids[0] != DISPID_UNKNOWN)
		return status;
	for (index = 0; index < self->count; ++index)
		if (!lstrcmpiW(self->names[index].name, names[0]))
			break;
	if (index == self->count) {
		if (FAILED(IWbemClassObject_Get(self->real, names[0], 0, NULL, NULL, NULL)) && !(method = has_method(self, names[0])))
			return DISP_E_UNKNOWNNAME;
		if (!(grown = allocate((self->count + 1) * sizeof *grown)))
			return E_OUTOFMEMORY;
		CopyMemory(grown, self->names, self->count * sizeof *grown);
		release_memory(self->names);
		self->names = grown;
		grown[index].name = copy_text(names[0]);
		grown[index].method = method;
		++self->count;
	}
	ids[0] = OWN_IDS + index;
	return count == 1 ? S_OK : DISP_E_UNKNOWNNAME;
}

/* What a method takes and gives, in the order a script writes them. */
typedef struct {
	BSTR name;
	LONG order;
	BOOL in, out;
} parameter;

enum { PARAMETERS = 32 };

static int read_parameters(IWbemClassObject *from, BOOL out, parameter *list, int count)
{
	BSTR name;
	int index;
	if (!from || FAILED(IWbemClassObject_BeginEnumeration(from, WBEM_FLAG_NONSYSTEM_ONLY)))
		return count;
	while (IWbemClassObject_Next(from, 0, &name, NULL, NULL, NULL) == S_OK) {
		IWbemQualifierSet *qualifiers = NULL;
		VARIANT order;
		for (index = 0; index < count && lstrcmpiW(list[index].name, name); ++index)
			;
		if (!lstrcmpiW(name, L"ReturnValue") || index == PARAMETERS || index < count) {
			if (index < count)
				list[index].out |= out;
			SysFreeString(name);
			continue;
		}
		VariantInit(&order);
		list[count].name = name;
		list[count].order = count;
		list[count].in = !out;
		list[count].out = out;
		if (SUCCEEDED(IWbemClassObject_GetPropertyQualifierSet(from, name, &qualifiers))) {
			if (SUCCEEDED(IWbemQualifierSet_Get(qualifiers, L"ID", 0, &order, NULL)) && V_VT(&order) == VT_I4)
				list[count].order = V_I4(&order);
			IWbemQualifierSet_Release(qualifiers);
		}
		VariantClear(&order);
		for (index = count++; index && list[index].order < list[index - 1].order; --index) {
			const parameter kept = list[index];
			list[index] = list[index - 1];
			list[index - 1] = kept;
		}
	}
	IWbemClassObject_EndEnumeration(from);
	return count;
}

static HRESULT call_method(object *self, const WCHAR *name, DISPPARAMS *given, VARIANT *result)
{
	IWbemClassObject *class = NULL, *takes = NULL, *gives = NULL, *in = NULL, *out = NULL;
	parameter list[PARAMETERS] = {{0}};
	int count = 0, index;
	BSTR path = NULL, method = SysAllocString(name);
	HRESULT status = class_of(self->real, self->of, &class);
	if (SUCCEEDED(status))
		status = IWbemClassObject_GetMethod(class, name, 0, &takes, &gives);
	if (SUCCEEDED(status)) {
		count = read_parameters(gives, TRUE, list, read_parameters(takes, FALSE, list, 0));
		if ((int)given->cArgs > count)
			status = WBEM_E_INVALID_METHOD_PARAMETERS;
	}
	if (SUCCEEDED(status) && takes)
		status = IWbemClassObject_SpawnInstance(takes, 0, &in);
	for (index = 0; SUCCEEDED(status) && index < (int)given->cArgs; ++index) {
		const VARIANT *const argument = given->rgvarg + given->cArgs - 1 - index;
		VARIANT value;
		if (!list[index].in || (V_VT(argument) == VT_ERROR && V_ERROR(argument) == DISP_E_PARAMNOTFOUND))
			continue;
		if (SUCCEEDED(status = from_script(argument, &value))) {
			status = IWbemClassObject_Put(in, list[index].name, 0, &value, 0);
			VariantClear(&value);
		}
	}
	if (SUCCEEDED(status)) {
		path = path_text(self->real, FALSE);
		status = path ? IWbemServices_ExecMethod(self->of->real, path, method, 0, NULL, in, &out, NULL) : WBEM_E_INVALID_OBJECT_PATH;
	}
	/* What the method gives goes into the variables the script named, and its value is that of the call. */
	for (index = 0; SUCCEEDED(status) && out && index < (int)given->cArgs; ++index) {
		VARIANT *const argument = given->rgvarg + given->cArgs - 1 - index;
		VARIANT value;
		VariantInit(&value);
		if (!list[index].out || V_VT(argument) != (VT_BYREF | VT_VARIANT) || FAILED(IWbemClassObject_Get(out, list[index].name, 0, &value, NULL, NULL)))
			continue;
		if (SUCCEEDED(status = to_script(&value, self->of))) {
			VariantClear(V_VARIANTREF(argument));
			*V_VARIANTREF(argument) = value;
		}
	}
	if (SUCCEEDED(status) && out && result) {
		VariantInit(result);
		if (SUCCEEDED(IWbemClassObject_Get(out, L"ReturnValue", 0, result, NULL, NULL)))
			status = to_script(result, self->of);
	}
	for (index = 0; index < count; ++index)
		SysFreeString(list[index].name);
	SysFreeString(path);
	SysFreeString(method);
	if (class)
		IWbemClassObject_Release(class);
	if (takes)
		IWbemClassObject_Release(takes);
	if (gives)
		IWbemClassObject_Release(gives);
	if (in)
		IWbemClassObject_Release(in);
	if (out)
		IWbemClassObject_Release(out);
	return status;
}

static HRESULT WINAPI object_Invoke(object *self, DISPID id, REFIID riid, LCID locale, WORD flags, DISPPARAMS *params, VARIANT *out, EXCEPINFO *info, UINT *wrong)
{
	IErrorInfo *said = NULL;
	const own_name *name;
	VARIANT value;
	HRESULT status;
	if (id < OWN_IDS || id >= OWN_IDS + self->count)
		return thing_Invoke(self, id, riid, locale, flags, params, out, info, wrong);
	name = &self->names[id - OWN_IDS];
	VariantInit(&value);
	SetErrorInfo(0, NULL);
	if (flags & (DISPATCH_PROPERTYPUT | DISPATCH_PROPERTYPUTREF)) {
		if (name->method || params->cArgs != 1)
			return name->method ? DISP_E_MEMBERNOTFOUND : DISP_E_BADPARAMCOUNT;
		if (SUCCEEDED(status = from_script(params->rgvarg, &value)))
			status = IWbemClassObject_Put(self->real, name->name, 0, &value, 0);
	} else if (name->method) {
		status = call_method(self, name->name, params, &value);
	} else if (params->cArgs) {
		return DISP_E_BADPARAMCOUNT;
	} else if (SUCCEEDED(status = IWbemClassObject_Get(self->real, name->name, 0, &value, NULL, NULL))) {
		status = to_script(&value, self->of);
	}
	if (SUCCEEDED(status)) {
		if (out)
			*out = value;
		else
			VariantClear(&value);
		return S_OK;
	}
	VariantClear(&value);
	tell(status);
	if (!info)
		return status;
	ZeroMemory(info, sizeof *info);
	info->scode = status;
	if (GetErrorInfo(0, &said) == S_OK) {
		IErrorInfo_GetSource(said, &info->bstrSource);
		IErrorInfo_GetDescription(said, &info->bstrDescription);
		IErrorInfo_Release(said);
	}
	return DISP_E_EXCEPTION;
}

static const void *const object_methods[] = {(void *)thing_QueryInterface, (void *)thing_AddRef, (void *)thing_Release, (void *)thing_GetTypeInfoCount,
	(void *)thing_GetTypeInfo, object_GetIDsOfNames, object_Invoke, object_Put, object_PutAsync, object_Delete, object_DeleteAsync, object_Instances,
	object_InstancesAsync, object_Subclasses, object_SubclassesAsync, object_Associators, object_AssociatorsAsync, object_References, object_ReferencesAsync,
	object_ExecMethod, object_ExecMethodAsync, object_Clone, object_GetObjectText, object_SpawnDerivedClass, object_SpawnInstance, object_CompareTo,
	object_get_Qualifiers, object_get_Properties, object_get_Methods, object_get_Derivation, object_get_Path, object_get_Security, object_Refresh,
	object_get_SystemProperties, object_GetText, object_SetFromText};

static void object_end(thing *face)
{
	object *const self = (object *)face;
	while (self->count)
		release_memory(self->names[--self->count].name);
	release_memory(self->names);
	if (self->security)
		IDispatch_Release(self->security);
	IWbemClassObject_Release(self->real);
	thing_Release(self->of);
}

static HRESULT object_more(thing *face, REFIID riid, void **out)
{
	return IsEqualGUID(riid, &IID_IWbemClassObject) ? IWbemClassObject_QueryInterface(((object *)face)->real, riid, out) : E_NOINTERFACE;
}

static const thing_kind object_kind = {{&IID_ISWbemObject, &IID_ISWbemObjectEx, &IID_ISWbemLastError}, object_members, ARRAYSIZE(object_members), object_end, object_more, .type = L"SWbemObjectEx"};

HRESULT object_new(IWbemClassObject *real, services *of, void *out)
{
	object *const made = thing_new(sizeof *made, object_methods, &object_kind);
	*(void **)out = made;
	if (!made)
		return E_OUTOFMEMORY;
	made->real = real;
	IWbemClassObject_AddRef(real);
	made->of = of;
	thing_AddRef(of);
	return S_OK;
}
