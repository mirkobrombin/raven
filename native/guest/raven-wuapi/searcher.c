/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wuapi component: searches, which find no updates. */
#include "wuapi.h"

/* ---- what a search found ---- */

typedef struct {
	thing base;
	IDispatch *roots, *updates, *warnings;
} search_result;

static void search_result_end(thing *base)
{
	search_result *const self = (search_result *)base;
	set_object(&self->roots, NULL);
	set_object(&self->updates, NULL);
	set_object(&self->warnings, NULL);
}

static HRESULT WINAPI search_result_get_ResultCode(search_result *self, OperationResultCode *out) { return out ? (*out = orcSucceeded, S_OK) : E_POINTER; }
static HRESULT WINAPI search_result_get_RootCategories(search_result *self, IDispatch **out) { return copy_object(out, self->roots); }
static HRESULT WINAPI search_result_get_Updates(search_result *self, IDispatch **out) { return copy_object(out, self->updates); }
static HRESULT WINAPI search_result_get_Warnings(search_result *self, IDispatch **out) { return copy_object(out, self->warnings); }

static const void *const search_result_methods[] = {BASE, (void *)search_result_get_ResultCode, (void *)search_result_get_RootCategories,
	(void *)search_result_get_Updates, (void *)search_result_get_Warnings};
static const thing_kind search_result_kind = {{&IID_ISearchResult}, search_result_members, ARRAYSIZE(search_result_members), search_result_end, .type = L"ISearchResult"};

static HRESULT search_result_new(IDispatch **out)
{
	search_result *const made = thing_new(sizeof *made, search_result_methods, &search_result_kind);
	*out = NULL;
	if (!made)
		return E_OUTOFMEMORY;
	made->roots = (IDispatch *)list_new(LIST_FIXED, TRUE, &IID_ICategoryCollection);
	made->updates = (IDispatch *)list_new(LIST_UPDATES, TRUE, NULL);
	made->warnings = (IDispatch *)list_new(LIST_FIXED, TRUE, &IID_IUpdateExceptionCollection);
	if (!made->roots || !made->updates || !made->warnings) {
		thing_Release(made);
		return E_OUTOFMEMORY;
	}
	*out = (IDispatch *)made;
	return S_OK;
}

/* ---- a search that tells when it is over ---- */

typedef struct {
	thing base;
	VARIANT state;
	IDispatch *result;
	/* The program's own object, or a way to it for one that only answers to names in its own apartment. */
	IUnknown *callback;
	IStream *named;
	HANDLE done;
} search_job;

static void search_job_end(thing *base)
{
	search_job *const self = (search_job *)base;
	VariantClear(&self->state);
	set_object(&self->result, NULL);
	if (self->callback)
		IUnknown_Release(self->callback);
	if (self->named)
		IStream_Release(self->named);
	if (self->done)
		CloseHandle(self->done);
}

static HRESULT WINAPI search_job_get_AsyncState(search_job *self, VARIANT *out)
{
	if (!out)
		return E_POINTER;
	VariantInit(out);
	return VariantCopy(out, &self->state);
}

static HRESULT WINAPI search_job_get_IsCompleted(search_job *self, VARIANT_BOOL *out)
{
	if (!out)
		return E_POINTER;
	*out = WaitForSingleObject(self->done, 0) == WAIT_OBJECT_0 ? VARIANT_TRUE : VARIANT_FALSE;
	return S_OK;
}

static HRESULT WINAPI search_job_CleanUp(search_job *self) { return WaitForSingleObject(self->done, INFINITE) == WAIT_OBJECT_0 ? S_OK : E_FAIL; }
static HRESULT WINAPI search_job_RequestAbort(search_job *self) { return S_OK; }

static const void *const search_job_methods[] = {BASE, (void *)search_job_get_AsyncState, (void *)search_job_get_IsCompleted, (void *)search_job_CleanUp,
	(void *)search_job_RequestAbort};
static const thing_kind search_job_kind = {{&IID_ISearchJob}, search_job_members, ARRAYSIZE(search_job_members), search_job_end, .type = L"ISearchJob"};
static const void *const callback_args_methods[] = {BASE};
static const thing_kind callback_args_kind = {{&IID_ISearchCompletedCallbackArgs}, NULL, 0, NULL, .type = L"ISearchCompletedCallbackArgs"};

static void tell_named(search_job *self, IDispatch *args)
{
	IDispatch *told = NULL;
	VARIANT given[2], out;
	DISPPARAMS params = {given, NULL, 2, 0};
	const HRESULT status = CoGetInterfaceAndReleaseStream(self->named, &IID_IDispatch, (void **)&told);
	self->named = NULL;
	if (FAILED(status))
		return;
	given[1].vt = given[0].vt = VT_DISPATCH;
	given[1].pdispVal = (IDispatch *)self;
	given[0].pdispVal = args;
	VariantInit(&out);
	IDispatch_Invoke(told, DISPID_VALUE, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_METHOD, &params, &out, NULL, NULL);
	VariantClear(&out);
	IDispatch_Release(told);
}

static DWORD WINAPI search_job_run(void *given)
{
	search_job *const self = given;
	const HRESULT entered = CoInitializeEx(NULL, COINIT_MULTITHREADED);
	thing *const args = thing_new(sizeof *args, callback_args_methods, &callback_args_kind);
	SetEvent(self->done);
	if (args && self->callback)
		((HRESULT (WINAPI *)(void *, void *, void *))(*(void ***)self->callback)[3])(self->callback, self, args);
	else if (args && self->named)
		tell_named(self, (IDispatch *)args);
	if (args)
		thing_Release(args);
	thing_Release(self);
	if (SUCCEEDED(entered))
		CoUninitialize();
	return 0;
}

/* ---- the searcher ---- */

typedef struct {
	thing base;
	BSTR client, service;
	VARIANT_BOOL upgrade, superseded, online, ignore;
	LONG server, scope;
} searcher;

static void searcher_end(thing *base)
{
	searcher *const self = (searcher *)base;
	SysFreeString(self->client);
	SysFreeString(self->service);
}

KEEPS_FLAG(searcher, CanAutomaticallyUpgradeService, upgrade)
KEEPS_TEXT(searcher, ClientApplicationID, client)
KEEPS_FLAG(searcher, IncludePotentiallySupersededUpdates, superseded)
KEEPS_FLAG(searcher, Online, online)
KEEPS_FLAG(searcher, IgnoreDownloadPriority, ignore)

static HRESULT WINAPI searcher_get_ServerSelection(searcher *self, LONG *out) { return out ? (*out = self->server, S_OK) : E_POINTER; }

static HRESULT WINAPI searcher_put_ServerSelection(searcher *self, LONG value)
{
	return value < ssDefault || value > ssOthers ? E_INVALIDARG : (self->server = value, S_OK);
}

static HRESULT WINAPI searcher_get_SearchScope(searcher *self, LONG *out) { return out ? (*out = self->scope, S_OK) : E_POINTER; }

/* The scopes: what the program may see, the computer's, the user's, all of them, and those of every user. */
static HRESULT WINAPI searcher_put_SearchScope(searcher *self, LONG value) { return value < 0 || value > 4 ? E_INVALIDARG : (self->scope = value, S_OK); }

static HRESULT WINAPI searcher_get_ServiceID(searcher *self, BSTR *out)
{
	if (!out)
		return E_POINTER;
	return self->service ? copy_text(out, self->service) : give_text(out, L"00000000-0000-0000-0000-000000000000");
}

static HRESULT WINAPI searcher_put_ServiceID(searcher *self, BSTR value)
{
	WCHAR read[37];
	const HRESULT status = read_service(value, read);
	BSTR made;
	if (FAILED(status))
		return status;
	made = SysAllocString(read);
	if (!made)
		return E_OUTOFMEMORY;
	SysFreeString(self->service);
	self->service = made;
	return S_OK;
}
