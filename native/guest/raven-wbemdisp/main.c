/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wbemdisp component: the locator, the last error, errors as scripts read them, and the entry points. */
#include "wbemdisp.h"

WCHAR *copy_text(const WCHAR *text)
{
	const int length = text ? lstrlenW(text) : 0;
	WCHAR *const made = allocate((length + 1) * sizeof(WCHAR));
	if (made && length)
		CopyMemory(made, text, length * sizeof(WCHAR));
	return made;
}

HRESULT finish(void *made, void *out)
{
	*(void **)out = made;
	return made ? S_OK : E_OUTOFMEMORY;
}

BSTR text_or_null(BSTR text) { return text && *text ? text : NULL; }

HRESULT tell(HRESULT status)
{
	static const struct {
		HRESULT status;
		const WCHAR *text;
	} texts[] = {{WBEM_E_FAILED, L"Generic failure "}, {WBEM_E_NOT_FOUND, L"Not found "}, {WBEM_E_ACCESS_DENIED, L"Access denied "},
		{WBEM_E_PROVIDER_FAILURE, L"Provider failure "}, {WBEM_E_TYPE_MISMATCH, L"Type mismatch "}, {WBEM_E_OUT_OF_MEMORY, L"Out of memory "},
		{WBEM_E_INVALID_CONTEXT, L"Invalid context "}, {WBEM_E_INVALID_PARAMETER, L"Invalid parameter "}, {WBEM_E_NOT_AVAILABLE, L"Not available "},
		{WBEM_E_CRITICAL_ERROR, L"Critical error "}, {WBEM_E_NOT_SUPPORTED, L"Not supported "}, {WBEM_E_INVALID_NAMESPACE, L"Invalid namespace "},
		{WBEM_E_INVALID_OBJECT, L"Invalid object "}, {WBEM_E_INVALID_CLASS, L"Invalid class "}, {WBEM_E_INVALID_QUERY, L"Invalid query "},
		{WBEM_E_INVALID_QUERY_TYPE, L"Invalid query type "}, {WBEM_E_PROVIDER_NOT_CAPABLE, L"Provider is not capable of the attempted operation "},
		{WBEM_E_INVALID_METHOD, L"Invalid method "}, {WBEM_E_INVALID_METHOD_PARAMETERS, L"Invalid method Parameter(s) "},
		{WBEM_E_INVALID_OBJECT_PATH, L"Invalid object path "}, {WBEM_E_READ_ONLY, L"The attempted operation is not permitted: read-only "},
		{(HRESULT)wbemErrTimedout, L"Timed out "}};
	ICreateErrorInfo *made;
	IErrorInfo *error;
	int index;
	if (SUCCEEDED(status))
		return status;
	for (index = 0; index < (int)ARRAYSIZE(texts); ++index)
		if (texts[index].status == status && SUCCEEDED(CreateErrorInfo(&made))) {
			ICreateErrorInfo_SetSource(made, (LPOLESTR)L"SWbemObjectEx");
			ICreateErrorInfo_SetDescription(made, (LPOLESTR)texts[index].text);
			if (SUCCEEDED(ICreateErrorInfo_QueryInterface(made, &IID_IErrorInfo, (void **)&error))) {
				SetErrorInfo(0, error);
				IErrorInfo_Release(error);
			}
			ICreateErrorInfo_Release(made);
			break;
		}
	return status;
}

/* ---- the locator ---- */

typedef struct {
	thing base;
	IDispatch *security;
} locator;

static HRESULT WINAPI locator_ConnectServer(locator *self, BSTR server, BSTR space, BSTR user, BSTR password, BSTR locale, BSTR authority, LONG flags, IDispatch *values,
	services **out)
{
	if (!out)
		return E_POINTER;
	return tell(services_connect(server, space, out));
}

static HRESULT WINAPI locator_get_Security(locator *self, void *out) { return security_of(&self->security, out); }

static const void *const locator_methods[] = {BASE, locator_ConnectServer, locator_get_Security};
static const member locator_members[] = {{L"ConnectServer", 7, METHOD, "ssssssmu", 'u', 8, 1}, {L"Security_", 8, GET, "", 'u', 0, 2}};

static void locator_end(thing *face)
{
	locator *const self = (locator *)face;
	if (self->security)
		IDispatch_Release(self->security);
}

static const thing_kind locator_kind = KIND(SWbemLocator, locator_members, locator_end, NULL, NULL);

static HRESULT locator_create(IDispatch **out) { return finish(thing_new(sizeof(locator), locator_methods, &locator_kind), out); }

/* ---- the last error ---- */

/* The object that describes the last failure, when the instrumentation left one. */
static HRESULT error_create(IDispatch **out)
{
	IErrorInfo *said = NULL;
	IWbemClassObject *real = NULL;
	services *of = NULL;
	HRESULT status = GetErrorInfo(0, &said);
	*out = NULL;
	if (status != S_OK)
		return WBEM_E_NOT_FOUND;
	status = IErrorInfo_QueryInterface(said, &IID_IWbemClassObject, (void **)&real);
	IErrorInfo_Release(said);
	if (FAILED(status))
		return WBEM_E_NOT_FOUND;
	if (SUCCEEDED(status = services_connect(NULL, NULL, &of))) {
		status = object_new(real, of, out);
		thing_Release(of);
	}
	IWbemClassObject_Release(real);
	return status;
}

/* ---- entry points ---- */

static const CLSID moniker_id = {0x172bddf8, 0xceea, 0x11d1, {0x8b, 0x05, 0x00, 0x60, 0x08, 0x06, 0xd9, 0xb6}};

static const struct {
	const CLSID *class;
	HRESULT (*create)(IDispatch **out);
} classes[] = {{&CLSID_SWbemLocator, locator_create}, {&CLSID_SWbemNamedValueSet, value_set_create}, {&CLSID_SWbemObjectPath, path_create},
	{&CLSID_SWbemLastError, error_create}, {&CLSID_SWbemSink, sink_create}, {&CLSID_SWbemDateTime, datetime_create}, {&CLSID_SWbemRefresher, refresher_create}};

HRESULT WINAPI DllGetClassObject(REFCLSID class, REFIID riid, void **out)
{
	int index;
	*out = NULL;
	if (IsEqualGUID(class, &moniker_id))
		return moniker_class(riid, out);
	for (index = 0; index < (int)ARRAYSIZE(classes); ++index)
		if (IsEqualGUID(class, classes[index].class))
			return class_object(classes[index].create, riid, out);
	return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void) { return objects ? S_FALSE : S_OK; }
/* The classes are in the registry of every prefix. */
HRESULT WINAPI DllRegisterServer(void) { return S_OK; }
HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
