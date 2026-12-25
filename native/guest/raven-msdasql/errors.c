/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msdasql component: what goes wrong in ODBC as errors of OLE DB, one record for each message, with the state and the number of the
 * driver (ISQLErrorInfo). The records carry the texts themselves, which the lookup class only hands back. */
#include "provider.h"

typedef struct {
	ISQLErrorInfo face;
	LONG references;
	WCHAR state[6];
	LONG number;
} detail;

static HRESULT WINAPI detail_QueryInterface(ISQLErrorInfo *face, REFIID riid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_ISQLErrorInfo) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	ISQLErrorInfo_AddRef(face);
	return S_OK;
}

static ULONG WINAPI detail_AddRef(ISQLErrorInfo *face) { return InterlockedIncrement(&CONTAINING_RECORD(face, detail, face)->references); }

static ULONG WINAPI detail_Release(ISQLErrorInfo *face)
{
	detail *const self = CONTAINING_RECORD(face, detail, face);
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		release_memory(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

static HRESULT WINAPI detail_GetSQLInfo(ISQLErrorInfo *face, BSTR *state, LONG *number)
{
	const detail *const self = CONTAINING_RECORD(face, detail, face);
	if (!state || !number)
		return E_INVALIDARG;
	*state = SysAllocString(self->state);
	*number = self->number;
	return *state ? S_OK : E_OUTOFMEMORY;
}

static ISQLErrorInfoVtbl detail_methods = {detail_QueryInterface, detail_AddRef, detail_Release, detail_GetSQLInfo};

/* The records of the thread's error, new ones when there are none yet. */
static IErrorRecords *start_records(void)
{
	IErrorRecords *made = NULL;
	return SUCCEEDED(CoCreateInstance(&CLSID_EXTENDEDERRORINFO, NULL, CLSCTX_INPROC_SERVER, &IID_IErrorRecords, (void **)&made)) ? made : NULL;
}

static void add_record(IErrorRecords *records, HRESULT status, REFIID iid, const WCHAR *state, LONG number, const WCHAR *text)
{
	ERRORINFO info = {status, number, CLSID_MSDASQL, *iid, 0};
	VARIANT texts[1];
	DISPPARAMS parameters = {texts, NULL, 1, 0};
	detail *const made = allocate(sizeof *made);
	if (!made)
		return;
	made->face.lpVtbl = &detail_methods;
	made->references = 1;
	made->number = number;
	lstrcpynW(made->state, state, ARRAYSIZE(made->state));
	InterlockedIncrement(&objects);
	V_VT(texts) = VT_BSTR;
	V_BSTR(texts) = SysAllocString(text);
	IErrorRecords_AddErrorRecord(records, &info, 1, &parameters, (IUnknown *)&made->face, 0);
	SysFreeString(V_BSTR(texts));
	ISQLErrorInfo_Release(&made->face);
}

static void set_records(IErrorRecords *records)
{
	IErrorInfo *info;
	if (SUCCEEDED(IErrorRecords_QueryInterface(records, &IID_IErrorInfo, (void **)&info))) {
		SetErrorInfo(0, info);
		IErrorInfo_Release(info);
	}
	IErrorRecords_Release(records);
}
