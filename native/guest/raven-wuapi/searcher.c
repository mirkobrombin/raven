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
