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

/* The code of OLE DB for a state of ODBC, by its beginning. */
static HRESULT code_of(const WCHAR *state)
{
	static const struct {
		const WCHAR *state;
		HRESULT status;
	} codes[] = {
		{L"28000", DB_SEC_E_AUTH_FAILED}, {L"42S02", DB_E_NOTABLE}, {L"S0002", DB_E_NOTABLE}, {L"42", DB_E_ERRORSINCOMMAND},
		{L"37000", DB_E_ERRORSINCOMMAND}, {L"S00", DB_E_ERRORSINCOMMAND}, {L"23", DB_E_INTEGRITYVIOLATION}, {L"07001", DB_E_PARAMNOTOPTIONAL},
		{L"07002", DB_E_PARAMNOTOPTIONAL}, {L"07006", DB_E_UNSUPPORTEDCONVERSION}, {L"22003", DB_E_DATAOVERFLOW}, {L"22018", DB_E_CANTCONVERTVALUE},
		{L"HYT", DB_E_ABORTLIMITREACHED}, {L"S1T00", DB_E_ABORTLIMITREACHED}, {L"HY008", DB_E_CANCELED}, {L"IM008", DB_E_CANCELED},
		{L"HY001", E_OUTOFMEMORY}, {L"25000", DB_E_OBJECTOPEN}, {L"HYC00", DB_E_NOTSUPPORTED}, {L"S1C00", DB_E_NOTSUPPORTED},
	};
	int index, length;
	for (index = 0; index < (int)ARRAYSIZE(codes); ++index) {
		for (length = 0; codes[index].state[length] && codes[index].state[length] == state[length];)
			++length;
		if (!codes[index].state[length])
			return codes[index].status;
	}
	return E_FAIL;
}

HRESULT fail(SQLSMALLINT kind, SQLHANDLE handle, REFIID iid)
{
	IErrorRecords *const records = start_records();
	HRESULT status = E_FAIL;
	SQLWCHAR state[6], text[1024];
	SQLINTEGER number;
	SQLSMALLINT length, count = 0;
	while (SQL_SUCCEEDED(SQLGetDiagRecW(kind, handle, count + 1, state, &number, text, ARRAYSIZE(text), &length)) && count < 32)
		if (!count++)
			status = code_of(state);
	/* A record that is added goes before the others: the first message of the driver is the last to come. */
	while (records && count && SQL_SUCCEEDED(SQLGetDiagRecW(kind, handle, count, state, &number, text, ARRAYSIZE(text), &length))) {
		add_record(records, status, iid, state, number, text);
		--count;
	}
	if (records)
		set_records(records);
	return status;
}

HRESULT fail_with(HRESULT status, REFIID iid, const WCHAR *text)
{
	IErrorRecords *const records = start_records();
	if (records) {
		add_record(records, status, iid, L"", 0, text);
		set_records(records);
	}
	return status;
}

/* the lookup */

static HRESULT WINAPI lookup_QueryInterface(IErrorLookup *face, REFIID riid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IErrorLookup) ? face : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI lookup_AddRef(IErrorLookup *face) { return 2; }

static ULONG WINAPI lookup_Release(IErrorLookup *face) { return 1; }

static HRESULT WINAPI lookup_GetErrorDescription(IErrorLookup *face, HRESULT status, DWORD id, DISPPARAMS *parameters, LCID locale, BSTR *from, BSTR *text)
{
	if (!from || !text)
		return E_INVALIDARG;
	*text = NULL;
	*from = SysAllocString(L"Microsoft OLE DB Provider for ODBC Drivers");
	if (parameters && parameters->cArgs && V_VT(parameters->rgvarg) == VT_BSTR)
		*text = SysAllocString(V_BSTR(parameters->rgvarg));
	return *from && *text ? S_OK : DB_E_BADLOOKUPID;
}

static HRESULT WINAPI lookup_GetHelpInfo(IErrorLookup *face, HRESULT status, DWORD id, LCID locale, BSTR *file, DWORD *context)
{
	if (!file || !context)
		return E_INVALIDARG;
	*file = NULL;
	*context = 0;
	return S_OK;
}

static HRESULT WINAPI lookup_ReleaseErrors(IErrorLookup *face, const DWORD id) { return S_OK; }

static IErrorLookupVtbl lookup_methods = {lookup_QueryInterface, lookup_AddRef, lookup_Release, lookup_GetErrorDescription, lookup_GetHelpInfo,
	lookup_ReleaseErrors};

static IErrorLookup lookup = {&lookup_methods};

HRESULT create_lookup(IUnknown *outer, REFIID riid, void **out)
{
	*out = NULL;
	return outer ? CLASS_E_NOAGGREGATION : lookup_QueryInterface(&lookup, riid, out);
}
