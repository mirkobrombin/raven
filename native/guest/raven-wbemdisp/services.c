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

static HRESULT WINAPI services_ExecMethodAsync(services *self, IDispatch *sink, BSTR path, BSTR method, IDispatch *parameters, LONG flags, IDispatch *values, IDispatch *context)
{
	IDispatch *result;
	const HRESULT status = run_method(self, path, method, parameters, flags, &result);
	if (result) {
		sink_object(sink, result, context);
		IDispatch_Release(result);
	}
	return sink_done(sink, status, context);
}

static HRESULT WINAPI services_get_Security(services *self, void *out) { return security_of(&self->security, out); }

static HRESULT WINAPI services_Put(services *self, IDispatch *object, LONG flags, IDispatch *values, void *out)
{
	IWbemClassObject *const real = object ? object_behind((IUnknown *)object) : NULL;
	VARIANT genus;
	BSTR path;
	HRESULT status;
	*(void **)out = NULL;
	if (!real)
		return tell(WBEM_E_INVALID_PARAMETER);
	VariantInit(&genus);
	IWbemClassObject_Get(real, L"__GENUS", 0, &genus, NULL, NULL);
	status = V_VT(&genus) == VT_I4 && V_I4(&genus) == WBEM_GENUS_CLASS ? IWbemServices_PutClass(self->real, real, flags & 3, NULL, NULL) :
		IWbemServices_PutInstance(self->real, real, flags & 3, NULL, NULL);
	if (SUCCEEDED(status)) {
		path = path_text(real, TRUE);
		status = path_new(path, out);
		SysFreeString(path);
	}
	IWbemClassObject_Release(real);
	return tell(status);
}

static HRESULT WINAPI services_PutAsync(services *self, IDispatch *sink, IDispatch *object, LONG flags, IDispatch *values, IDispatch *context)
{
	IDispatch *path;
	const HRESULT status = services_Put(self, object, flags, values, &path);
	if (path) {
		sink_path(sink, path, context);
		IDispatch_Release(path);
	}
	return sink_done(sink, status, context);
}

static const void *const services_methods[] = {BASE, services_Get, services_GetAsync, services_Delete, services_DeleteAsync, services_InstancesOf,
	services_InstancesOfAsync, services_SubclassesOf, services_SubclassesOfAsync, services_ExecQuery, services_ExecQueryAsync, services_AssociatorsOf,
	services_AssociatorsOfAsync, services_ReferencesTo, services_ReferencesToAsync, services_ExecNotificationQuery, services_ExecNotificationQueryAsync,
	services_ExecMethod, services_ExecMethodAsync, services_get_Security, services_Put, services_PutAsync};
static const member services_members[] = {{L"Get", 7, METHOD, "slu", 'u', 3, 1}, {L"GetAsync", 8, METHOD, "usluu", 0, 4, 2}, {L"Delete", 9, METHOD, "slu", 0, 2, 3},
	{L"DeleteAsync", 10, METHOD, "usluu", 0, 3, 4}, {L"InstancesOf", 11, METHOD, "slu", 'u', 2, 5}, {L"InstancesOfAsync", 12, METHOD, "usluu", 0, 3, 6},
	{L"SubclassesOf", 13, METHOD, "slu", 'u', 3, 7}, {L"SubclassesOfAsync", 14, METHOD, "usluu", 0, 4, 8}, {L"ExecQuery", 15, METHOD, "sslu", 'u', 3, 9},
	{L"ExecQueryAsync", 16, METHOD, "ussluu", 0, 4, 10}, {L"AssociatorsOf", 17, METHOD, "sssssbbsslu", 'u', 10, 11},
	{L"AssociatorsOfAsync", 18, METHOD, "usssssbbssluu", 0, 11, 12}, {L"ReferencesTo", 19, METHOD, "sssbbslu", 'u', 7, 13},
	{L"ReferencesToAsync", 20, METHOD, "usssbbsluu", 0, 8, 14}, {L"ExecNotificationQuery", 21, METHOD, "sslu", 'u', 3, 15},
	{L"ExecNotificationQueryAsync", 22, METHOD, "ussluu", 0, 4, 16}, {L"ExecMethod", 23, METHOD, "ssulu", 'u', 3, 17},
	{L"ExecMethodAsync", 24, METHOD, "ussuluu", 0, 4, 18}, {L"Security_", 25, GET, "", 'u', 0, 19}, {L"Put", 26, METHOD, "ulu", 'u', 2, 20},
	{L"PutAsync", 27, METHOD, "uuluu", 0, 3, 21}};

static void services_end(thing *face)
{
	services *const self = (services *)face;
	IWbemServices_Release(self->real);
	if (self->security)
		IDispatch_Release(self->security);
	release_memory(self->server);
	release_memory(self->space);
}

static HRESULT services_more(thing *face, REFIID riid, void **out)
{
	return IsEqualGUID(riid, &IID_IWbemServices) ? IWbemServices_QueryInterface(((services *)face)->real, riid, out) : E_NOINTERFACE;
}

static const thing_kind services_kind = {{&IID_ISWbemServices, &IID_ISWbemServicesEx}, services_members, ARRAYSIZE(services_members), services_end, services_more, .type = L"SWbemServicesEx"};

HRESULT services_new(IWbemServices *real, const WCHAR *server, const WCHAR *space, services **out)
{
	services *const made = thing_new(sizeof *made, services_methods, &services_kind);
	*out = made;
	if (!made)
		return E_OUTOFMEMORY;
	made->real = real;
	IWbemServices_AddRef(real);
	made->server = copy_text(server);
	made->space = copy_text(space);
	return S_OK;
}

HRESULT services_connect(const WCHAR *server, const WCHAR *space, services **out)
{
	const WCHAR *const place = space && *space ? space : L"root\\cimv2", *const host = server && *server ? server : L".";
	IWbemLocator *locator;
	IWbemServices *real = NULL;
	WCHAR *whole = joined(joined(joined(copy_text(L"\\\\"), host), L"\\"), place), *at;
	BSTR path;
	HRESULT status;
	*out = NULL;
	for (at = whole; at && *at; ++at)
		if (*at == '/')
			*at = '\\';
	path = SysAllocString(whole);
	release_memory(whole);
	if (!path)
		return E_OUTOFMEMORY;
	if (SUCCEEDED(status = CoCreateInstance(&locator_class, NULL, CLSCTX_INPROC_SERVER, &IID_IWbemLocator, (void **)&locator))) {
		status = IWbemLocator_ConnectServer(locator, path, NULL, NULL, NULL, 0, NULL, NULL, &real);
		IWbemLocator_Release(locator);
	}
	if (SUCCEEDED(status)) {
		status = services_new(real, server, place, out);
		IWbemServices_Release(real);
	}
	SysFreeString(path);
	return status;
}
