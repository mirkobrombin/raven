/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wbemdisp component: a connection to a namespace, the queries on it and the methods run through it. */
#include "wbemdisp.h"

static const CLSID locator_class = {0x4590f811, 0x1d3a, 0x11d0, {0x89, 0x1f, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24}};

/* ---- the text of queries ---- */

static WCHAR *joined(WCHAR *text, const WCHAR *more)
{
	const int length = lstrlenW(text), added = lstrlenW(more);
	WCHAR *const made = allocate((length + added + 1) * sizeof(WCHAR));
	if (made) {
		CopyMemory(made, text, length * sizeof(WCHAR));
		CopyMemory(made + length, more, added * sizeof(WCHAR));
	}
	release_memory(text);
	return made;
}

WCHAR *ties_query(const WCHAR *path, BOOL references, const WCHAR *tie, const WCHAR *result, const WCHAR *result_role, const WCHAR *role, BOOL classes, BOOL schema,
	const WCHAR *tie_qualifier, const WCHAR *qualifier)
{
	const struct {
		const WCHAR *name, *value;
	} terms[] = {{L" AssocClass = ", tie}, {L" ResultClass = ", result}, {L" ResultRole = ", result_role}, {L" Role = ", role}, {L" ClassDefsOnly", classes ? L" " : NULL},
		{L" SchemaOnly", schema ? L" " : NULL}, {L" RequiredAssocQualifier = ", tie_qualifier}, {L" RequiredQualifier = ", qualifier}};
	WCHAR *text = joined(copy_text(references ? L"REFERENCES OF {" : L"ASSOCIATORS OF {"), path ? path : L"");
	BOOL told = FALSE;
	int index;
	text = joined(text, L"}");
	for (index = 0; index < (int)ARRAYSIZE(terms); ++index)
		if (terms[index].value && *terms[index].value) {
			if (!told)
				text = joined(text, L" WHERE");
			text = joined(joined(text, terms[index].name), terms[index].value);
			told = TRUE;
		}
	return text;
}

/* ---- the members ---- */

static HRESULT WINAPI services_Get(services *self, BSTR path, LONG flags, IDispatch *values, void *out)
{
	IWbemClassObject *real = NULL;
	HRESULT status;
	*(void **)out = NULL;
	/* Without a path, a class to fill. */
	status = IWbemServices_GetObject(self->real, text_or_null(path), flags & WBEM_FLAG_USE_AMENDED_QUALIFIERS, NULL, &real, NULL);
	if (FAILED(status))
		return tell(status);
	status = object_new(real, self, out);
	IWbemClassObject_Release(real);
	return status;
}

static HRESULT WINAPI services_GetAsync(services *self, IDispatch *sink, BSTR path, LONG flags, IDispatch *values, IDispatch *context)
{
	IDispatch *object;
	const HRESULT status = services_Get(self, path, flags, values, &object);
	if (object) {
		sink_object(sink, object, context);
		IDispatch_Release(object);
	}
	return sink_done(sink, status, context);
}

static HRESULT WINAPI services_Delete(services *self, BSTR path, LONG flags, IDispatch *values)
{
	const BOOL instance = path && (StrChrW(path, '=') || StrChrW(path, '@'));
	return tell(instance ? IWbemServices_DeleteInstance(self->real, path, 0, NULL, NULL) : IWbemServices_DeleteClass(self->real, path, 0, NULL, NULL));
}

static HRESULT WINAPI services_DeleteAsync(services *self, IDispatch *sink, BSTR path, LONG flags, IDispatch *values, IDispatch *context)
{
	return sink_done(sink, services_Delete(self, path, flags, values), context);
}

static HRESULT WINAPI services_InstancesOf(services *self, BSTR name, LONG flags, IDispatch *values, void *out) { return set_instances(self, name, flags, out); }

static HRESULT WINAPI services_InstancesOfAsync(services *self, IDispatch *sink, BSTR name, LONG flags, IDispatch *values, IDispatch *context)
{
	IDispatch *set;
	const HRESULT status = set_instances(self, name, flags, &set);
	return sink_list(sink, status, set, context);
}

static HRESULT WINAPI services_SubclassesOf(services *self, BSTR name, LONG flags, IDispatch *values, void *out) { return set_classes(self, name, flags, out); }

static HRESULT WINAPI services_SubclassesOfAsync(services *self, IDispatch *sink, BSTR name, LONG flags, IDispatch *values, IDispatch *context)
{
	IDispatch *set;
	const HRESULT status = set_classes(self, name, flags, &set);
	return sink_list(sink, status, set, context);
}

static BOOL is_language(BSTR language) { return !text_or_null(language) || !lstrcmpiW(language, L"WQL"); }

static HRESULT WINAPI services_ExecQuery(services *self, BSTR text, BSTR language, LONG flags, IDispatch *values, void *out)
{
	*(void **)out = NULL;
	return is_language(language) ? set_query(self, text, flags, out) : tell(WBEM_E_INVALID_QUERY_TYPE);
}

static HRESULT WINAPI services_ExecQueryAsync(services *self, IDispatch *sink, BSTR text, BSTR language, LONG flags, IDispatch *values, IDispatch *context)
{
	IDispatch *set;
	const HRESULT status = services_ExecQuery(self, text, language, flags, values, &set);
	return sink_list(sink, status, set, context);
}

static HRESULT WINAPI services_AssociatorsOf(services *self, BSTR path, BSTR tie, BSTR result, BSTR result_role, BSTR role, VARIANT_BOOL classes, VARIANT_BOOL schema,
	BSTR tie_qualifier, BSTR qualifier, LONG flags, IDispatch *values, void *out)
{
	WCHAR *const text = ties_query(path, FALSE, tie, result, result_role, role, classes, schema, tie_qualifier, qualifier);
	const HRESULT status = set_query(self, text, flags, out);
	release_memory(text);
	return status;
}

static HRESULT WINAPI services_AssociatorsOfAsync(services *self, IDispatch *sink, BSTR path, BSTR tie, BSTR result, BSTR result_role, BSTR role, VARIANT_BOOL classes,
	VARIANT_BOOL schema, BSTR tie_qualifier, BSTR qualifier, LONG flags, IDispatch *values, IDispatch *context)
{
	IDispatch *set;
	const HRESULT status = services_AssociatorsOf(self, path, tie, result, result_role, role, classes, schema, tie_qualifier, qualifier, flags, values, &set);
	return sink_list(sink, status, set, context);
}

static HRESULT WINAPI services_ReferencesTo(services *self, BSTR path, BSTR result, BSTR role, VARIANT_BOOL classes, VARIANT_BOOL schema, BSTR qualifier, LONG flags,
	IDispatch *values, void *out)
{
	WCHAR *const text = ties_query(path, TRUE, NULL, result, NULL, role, classes, schema, NULL, qualifier);
	const HRESULT status = set_query(self, text, flags, out);
	release_memory(text);
	return status;
}

static HRESULT WINAPI services_ReferencesToAsync(services *self, IDispatch *sink, BSTR path, BSTR result, BSTR role, VARIANT_BOOL classes, VARIANT_BOOL schema,
	BSTR qualifier, LONG flags, IDispatch *values, IDispatch *context)
{
	IDispatch *set;
	const HRESULT status = services_ReferencesTo(self, path, result, role, classes, schema, qualifier, flags, values, &set);
	return sink_list(sink, status, set, context);
}

static HRESULT WINAPI services_ExecNotificationQuery(services *self, BSTR text, BSTR language, LONG flags, IDispatch *values, void *out)
{
	*(void **)out = NULL;
	return is_language(language) ? events_new(self, text, flags, out) : tell(WBEM_E_INVALID_QUERY_TYPE);
}

static HRESULT WINAPI services_ExecNotificationQueryAsync(services *self, IDispatch *sink, BSTR text, BSTR language, LONG flags, IDispatch *values, IDispatch *context)
{
	IDispatch *events;
	HRESULT status = services_ExecNotificationQuery(self, text, language, flags, values, &events);
	if (FAILED(status))
		return status;
	status = sink_events(sink, events, context);
	IDispatch_Release(events);
	return status;
}

HRESULT run_method(services *of, const WCHAR *path, const WCHAR *method, IDispatch *parameters, LONG flags, void *out)
{
	IWbemClassObject *const in = parameters ? object_behind((IUnknown *)parameters) : NULL;
	IWbemClassObject *result = NULL;
	const BSTR place = SysAllocString(path), name = SysAllocString(method);
	HRESULT status = IWbemServices_ExecMethod(of->real, place, name, 0, NULL, in, &result, NULL);
	*(void **)out = NULL;
	SysFreeString(place);
	SysFreeString(name);
	if (in)
		IWbemClassObject_Release(in);
	if (SUCCEEDED(status) && result)
		status = object_new(result, of, out);
	if (result)
		IWbemClassObject_Release(result);
	return tell(status);
}

static HRESULT WINAPI services_ExecMethod(services *self, BSTR path, BSTR method, IDispatch *parameters, LONG flags, IDispatch *values, void *out)
{
	return run_method(self, path, method, parameters, flags, out);
}
