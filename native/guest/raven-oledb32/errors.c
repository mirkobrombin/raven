/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven oledb32 component: the errors of OLE DB (IErrorRecords), one record for each layer a failure went through, the last one first. What a
 * record means is told by the provider (IErrorLookup), whom the registry names, or by OLE DB for its own codes. */
#include "data.h"

typedef struct {
	ERRORINFO info;
	DWORD lookup, dynamic;
	DISPPARAMS parameters;
	IUnknown *custom;
} record;

typedef struct {
	IErrorInfo face;
	IErrorRecords list;
	LONG references;
	record *records;
	ULONG count;
} errors;

/* One record, seen as a whole error. */
typedef struct {
	IErrorInfo face;
	LONG references;
	errors *owner;
	ULONG index;
	LCID locale;
} single;

static const struct {
	HRESULT status;
	const WCHAR *text;
} meanings[] = {
	{DB_E_BADACCESSORHANDLE, L"Accessor is invalid."}, {DB_E_BADROWHANDLE, L"Row handle is invalid."}, {DB_E_OBJECTOPEN, L"Object was open."},
	{DB_E_CANTCONVERTVALUE, L"A value could not be converted to the type that was asked for."}, {DB_E_BADBINDINFO, L"Binding information is invalid."},
	{DB_SEC_E_PERMISSIONDENIED, L"Permission denied."}, {DB_E_NOCOMMAND, L"Command text was not set for the command object."},
	{DB_E_BADCOLUMNID, L"Column ID is invalid."}, {DB_E_ERRORSINCOMMAND, L"Command contained one or more errors."},
	{DB_E_CANTCANCEL, L"Command cannot be cancelled."}, {DB_E_NOTFOUND, L"Item was not found."}, {DB_E_UNSUPPORTEDCONVERSION, L"Conversion is not supported."},
	{DB_E_ERRORSOCCURRED, L"Multiple-step OLE DB operation generated errors. Check each OLE DB status value, if available. No work was done."},
	{DB_E_NOAGGREGATION, L"Object cannot be aggregated."}, {DB_E_DELETEDROW, L"Row handle referred to a deleted row."},
	{DB_E_CANTFETCHBACKWARDS, L"Rowset does not support fetching backward."}, {DB_E_ROWSNOTRELEASED, L"Row handles must all be released before new ones can be obtained."},
	{DB_E_CANTSCROLLBACKWARDS, L"Rowset does not support scrolling backward."}, {DB_E_INTEGRITYVIOLATION, L"A value violated the integrity constraints for a column or table."},
	{DB_E_ABORTLIMITREACHED, L"Execution stopped because a resource limit was reached. No results were returned."}, {DB_E_NOTABLE, L"Table does not exist."},
	{DB_E_CONCURRENCYVIOLATION, L"Concurrency violation occurred."}, {DB_E_BADTABLEID, L"Table ID is invalid."}, {DB_E_BADTYPE, L"Type is invalid."},
	{DB_E_NOTPREPARED, L"Command was not prepared."}, {DB_SEC_E_AUTH_FAILED, L"Authentication failed."}, {DB_E_CANCELED, L"Operation was cancelled."},
	{DB_E_PARAMUNAVAILABLE, L"Parameter information is not available."}, {DB_E_ALREADYINITIALIZED, L"Object is already initialized."},
	{DB_E_NOTSUPPORTED, L"The provider does not support this operation."}, {DB_E_BADORDINAL, L"Column ordinal is invalid."},
	{DB_E_DATAOVERFLOW, L"Data value is too large to be represented by the requested type."}, {DB_E_BADINITSTRING, L"Format of the initialization string does not conform to the OLE DB specification."},
	{DB_E_CANNOTCONNECT, L"Unable to connect to the data source."}, {DB_E_TIMEOUT, L"The timeout expired."}, {DB_E_READONLY, L"The object is read-only."},
	{REGDB_E_CLASSNOTREG, L"Provider cannot be found. It may not be properly installed."}, {E_NOINTERFACE, L"No such interface supported."},
	{E_OUTOFMEMORY, L"Out of memory."}, {E_FAIL, L"Unspecified error."}, {E_UNEXPECTED, L"Catastrophic failure."},
};

const WCHAR *describe(HRESULT status)
{
	int index;
	for (index = 0; index < (int)ARRAYSIZE(meanings); ++index)
		if (meanings[index].status == status)
			return meanings[index].text;
	return NULL;
}

/* The provider's own explainer, which its class names in the registry. */
static IErrorLookup *find_lookup(const CLSID *provider)
{
	WCHAR id[40], path[128], key[40];
	IErrorLookup *found = NULL;
	CLSID lookup;
	DWORD index;
	HKEY errors_key;
	StringFromGUID2(provider, id, ARRAYSIZE(id));
	wsprintfW(path, L"CLSID\\%s\\ExtendedErrors", id);
	if (RegOpenKeyExW(HKEY_CLASSES_ROOT, path, 0, KEY_READ, &errors_key))
		return NULL;
	for (index = 0; !found && !RegEnumKeyW(errors_key, index, key, ARRAYSIZE(key)); ++index)
		if (FAILED(CLSIDFromString(key, &lookup)) ||
			FAILED(CoCreateInstance(&lookup, NULL, CLSCTX_INPROC_SERVER, &IID_IErrorLookup, (void **)&found)))
			found = NULL;
	RegCloseKey(errors_key);
	return found;
}

static HRESULT get_text(const errors *self, ULONG index, LCID locale, BOOL source, BSTR *out)
{
	const record *const from = self->records + index;
	const WCHAR *const known = describe(from->info.hrError);
	IErrorLookup *lookup;
	BSTR texts[2] = {NULL, NULL};
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (index >= self->count)
		return DB_E_BADRECORDNUM;
	if (from->lookup != IDENTIFIER_SDK_ERROR && (lookup = find_lookup(&from->info.clsid))) {
		const HRESULT status = IErrorLookup_GetErrorDescription(lookup, from->info.hrError, from->lookup, (DISPPARAMS *)&from->parameters, locale,
			texts, texts + 1);
		IErrorLookup_Release(lookup);
		if (SUCCEEDED(status) && texts[!source]) {
			*out = texts[!source];
			SysFreeString(texts[source]);
			return S_OK;
		}
		SysFreeString(texts[0]);
		SysFreeString(texts[1]);
	}
	if (source)
		*out = SysAllocString(L"OLE DB");
	else if (known)
		*out = SysAllocString(known);
	else {
		WCHAR text[256];
		if (!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, from->info.hrError, 0, text, ARRAYSIZE(text), NULL))
			wsprintfW(text, L"Error 0x%08lx.", from->info.hrError);
		*out = SysAllocString(text);
	}
	return *out ? S_OK : E_OUTOFMEMORY;
}

static HRESULT get_help(const errors *self, ULONG index, LCID locale, BSTR *file, DWORD *context)
{
	const record *const from = self->records + index;
	IErrorLookup *lookup;
	DWORD unused_context = 0;
	BSTR unused = NULL;
	HRESULT status = S_OK;
	if (index >= self->count)
		return DB_E_BADRECORDNUM;
	if (from->lookup != IDENTIFIER_SDK_ERROR && (lookup = find_lookup(&from->info.clsid))) {
		status = IErrorLookup_GetHelpInfo(lookup, from->info.hrError, from->lookup, locale, file ? file : &unused, context ? context : &unused_context);
		IErrorLookup_Release(lookup);
		SysFreeString(unused);
	}
	return status;
}

/* a single record */

static HRESULT WINAPI single_QueryInterface(IErrorInfo *face, REFIID riid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IErrorInfo) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IErrorInfo_AddRef(face);
	return S_OK;
}

static ULONG WINAPI single_AddRef(IErrorInfo *face) { return InterlockedIncrement(&CONTAINING_RECORD(face, single, face)->references); }

static ULONG WINAPI single_Release(IErrorInfo *face)
{
	single *const self = CONTAINING_RECORD(face, single, face);
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		IErrorInfo_Release(&self->owner->face);
		release_memory(self);
	}
	return left;
}

static HRESULT WINAPI single_GetGUID(IErrorInfo *face, GUID *out)
{
	const single *const self = CONTAINING_RECORD(face, single, face);
	if (!out)
		return E_INVALIDARG;
	*out = self->owner->records[self->index].info.iid;
	return S_OK;
}

static HRESULT WINAPI single_GetSource(IErrorInfo *face, BSTR *out)
{
	const single *const self = CONTAINING_RECORD(face, single, face);
	return get_text(self->owner, self->index, self->locale, TRUE, out);
}

static HRESULT WINAPI single_GetDescription(IErrorInfo *face, BSTR *out)
{
	const single *const self = CONTAINING_RECORD(face, single, face);
	return get_text(self->owner, self->index, self->locale, FALSE, out);
}

static HRESULT WINAPI single_GetHelpFile(IErrorInfo *face, BSTR *out)
{
	const single *const self = CONTAINING_RECORD(face, single, face);
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return get_help(self->owner, self->index, self->locale, out, NULL);
}

static HRESULT WINAPI single_GetHelpContext(IErrorInfo *face, DWORD *out)
{
	const single *const self = CONTAINING_RECORD(face, single, face);
	if (!out)
		return E_INVALIDARG;
	*out = 0;
	return get_help(self->owner, self->index, self->locale, NULL, out);
}

static IErrorInfoVtbl single_methods = {single_QueryInterface, single_AddRef, single_Release, single_GetGUID, single_GetSource,
	single_GetDescription, single_GetHelpFile, single_GetHelpContext};

/* the whole: what it says of itself is what its last record says */

static void free_parameters(DISPPARAMS *parameters)
{
	UINT index;
	for (index = 0; index < parameters->cArgs; ++index)
		VariantClear(parameters->rgvarg + index);
	CoTaskMemFree(parameters->rgvarg);
	CoTaskMemFree(parameters->rgdispidNamedArgs);
	ZeroMemory(parameters, sizeof *parameters);
}

static HRESULT copy_parameters(const DISPPARAMS *from, DISPPARAMS *out)
{
	UINT index;
	ZeroMemory(out, sizeof *out);
	if (!from || !from->cArgs)
		return S_OK;
	if (!(out->rgvarg = CoTaskMemAlloc(from->cArgs * sizeof *out->rgvarg)))
		return E_OUTOFMEMORY;
	ZeroMemory(out->rgvarg, from->cArgs * sizeof *out->rgvarg);
	out->cArgs = from->cArgs;
	for (index = 0; index < from->cArgs; ++index)
		if (FAILED(VariantCopy(out->rgvarg + index, from->rgvarg + index))) {
			free_parameters(out);
			return E_OUTOFMEMORY;
		}
	if (from->cNamedArgs) {
		if (!(out->rgdispidNamedArgs = CoTaskMemAlloc(from->cNamedArgs * sizeof(DISPID)))) {
			free_parameters(out);
			return E_OUTOFMEMORY;
		}
		CopyMemory(out->rgdispidNamedArgs, from->rgdispidNamedArgs, from->cNamedArgs * sizeof(DISPID));
		out->cNamedArgs = from->cNamedArgs;
	}
	return S_OK;
}

static HRESULT WINAPI errors_QueryInterface(IErrorInfo *face, REFIID riid, void **out)
{
	errors *const self = CONTAINING_RECORD(face, errors, face);
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IErrorInfo) ? (void *)&self->face :
		IsEqualGUID(riid, &IID_IErrorRecords) ? (void *)&self->list : NULL;
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&self->references);
	return S_OK;
}

static ULONG WINAPI errors_AddRef(IErrorInfo *face) { return InterlockedIncrement(&CONTAINING_RECORD(face, errors, face)->references); }

static ULONG WINAPI errors_Release(IErrorInfo *face)
{
	errors *const self = CONTAINING_RECORD(face, errors, face);
	const ULONG left = InterlockedDecrement(&self->references);
	ULONG index;
	if (left)
		return left;
	for (index = 0; index < self->count; ++index) {
		record *const each = self->records + index;
		if (each->dynamic) {
			IErrorLookup *const lookup = find_lookup(&each->info.clsid);
			if (lookup) {
				IErrorLookup_ReleaseErrors(lookup, each->dynamic);
				IErrorLookup_Release(lookup);
			}
		}
		if (each->custom)
			IUnknown_Release(each->custom);
		free_parameters(&each->parameters);
	}
	release_memory(self->records);
	release_memory(self);
	InterlockedDecrement(&objects);
	return 0;
}

static HRESULT WINAPI errors_GetGUID(IErrorInfo *face, GUID *out)
{
	const errors *const self = CONTAINING_RECORD(face, errors, face);
	if (!out)
		return E_INVALIDARG;
	*out = self->count ? self->records[0].info.iid : GUID_NULL;
	return S_OK;
}

static HRESULT WINAPI errors_GetSource(IErrorInfo *face, BSTR *out)
{
	return get_text(CONTAINING_RECORD(face, errors, face), 0, LOCALE_USER_DEFAULT, TRUE, out);
}

static HRESULT WINAPI errors_GetDescription(IErrorInfo *face, BSTR *out)
{
	return get_text(CONTAINING_RECORD(face, errors, face), 0, LOCALE_USER_DEFAULT, FALSE, out);
}

static HRESULT WINAPI errors_GetHelpFile(IErrorInfo *face, BSTR *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return get_help(CONTAINING_RECORD(face, errors, face), 0, LOCALE_USER_DEFAULT, out, NULL);
}

static HRESULT WINAPI errors_GetHelpContext(IErrorInfo *face, DWORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = 0;
	return get_help(CONTAINING_RECORD(face, errors, face), 0, LOCALE_USER_DEFAULT, NULL, out);
}

static IErrorInfoVtbl errors_methods = {errors_QueryInterface, errors_AddRef, errors_Release, errors_GetGUID, errors_GetSource,
	errors_GetDescription, errors_GetHelpFile, errors_GetHelpContext};

static HRESULT WINAPI list_QueryInterface(IErrorRecords *face, REFIID riid, void **out)
{
	return errors_QueryInterface(&CONTAINING_RECORD(face, errors, list)->face, riid, out);
}

static ULONG WINAPI list_AddRef(IErrorRecords *face) { return errors_AddRef(&CONTAINING_RECORD(face, errors, list)->face); }

static ULONG WINAPI list_Release(IErrorRecords *face) { return errors_Release(&CONTAINING_RECORD(face, errors, list)->face); }

static HRESULT WINAPI list_AddErrorRecord(IErrorRecords *face, ERRORINFO *info, DWORD lookup, DISPPARAMS *parameters, IUnknown *custom, DWORD dynamic)
{
	errors *const self = CONTAINING_RECORD(face, errors, list);
	record *grown, made = {.lookup = lookup, .dynamic = dynamic, .custom = custom};
	HRESULT status;
	if (!info)
		return E_INVALIDARG;
	made.info = *info;
	if (FAILED(status = copy_parameters(parameters, &made.parameters)))
		return status;
	if (!(grown = allocate((self->count + 1) * sizeof *grown))) {
		free_parameters(&made.parameters);
		return E_OUTOFMEMORY;
	}
	if (custom)
		IUnknown_AddRef(custom);
	*grown = made;
	CopyMemory(grown + 1, self->records, self->count * sizeof *grown);
	release_memory(self->records);
	self->records = grown;
	++self->count;
	return S_OK;
}

static HRESULT WINAPI list_GetBasicErrorInfo(IErrorRecords *face, ULONG index, ERRORINFO *out)
{
	const errors *const self = CONTAINING_RECORD(face, errors, list);
	if (!out)
		return E_INVALIDARG;
	if (index >= self->count)
		return DB_E_BADRECORDNUM;
	*out = self->records[index].info;
	return S_OK;
}

static HRESULT WINAPI list_GetCustomErrorObject(IErrorRecords *face, ULONG index, REFIID riid, IUnknown **out)
{
	const errors *const self = CONTAINING_RECORD(face, errors, list);
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (index >= self->count)
		return DB_E_BADRECORDNUM;
	return self->records[index].custom ? IUnknown_QueryInterface(self->records[index].custom, riid, (void **)out) : S_OK;
}

static HRESULT WINAPI list_GetErrorInfo(IErrorRecords *face, ULONG index, LCID locale, IErrorInfo **out)
{
	errors *const self = CONTAINING_RECORD(face, errors, list);
	single *made;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (index >= self->count)
		return DB_E_BADRECORDNUM;
	if (!(made = allocate(sizeof *made)))
		return E_OUTOFMEMORY;
	made->face.lpVtbl = &single_methods;
	made->references = 1;
	made->owner = self;
	made->index = index;
	made->locale = locale;
	IErrorInfo_AddRef(&self->face);
	*out = &made->face;
	return S_OK;
}

static HRESULT WINAPI list_GetErrorParameters(IErrorRecords *face, ULONG index, DISPPARAMS *out)
{
	const errors *const self = CONTAINING_RECORD(face, errors, list);
	if (!out)
		return E_INVALIDARG;
	return index < self->count ? copy_parameters(&self->records[index].parameters, out) : DB_E_BADRECORDNUM;
}

static HRESULT WINAPI list_GetRecordCount(IErrorRecords *face, ULONG *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = CONTAINING_RECORD(face, errors, list)->count;
	return S_OK;
}

static IErrorRecordsVtbl list_methods = {list_QueryInterface, list_AddRef, list_Release, list_AddErrorRecord, list_GetBasicErrorInfo,
	list_GetCustomErrorObject, list_GetErrorInfo, list_GetErrorParameters, list_GetRecordCount};

HRESULT create_errors(IUnknown *outer, REFIID riid, void **out)
{
	errors *self;
	HRESULT status;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	if (!(self = allocate(sizeof *self)))
		return E_OUTOFMEMORY;
	self->face.lpVtbl = &errors_methods;
	self->list.lpVtbl = &list_methods;
	self->references = 1;
	InterlockedIncrement(&objects);
	status = errors_QueryInterface(&self->face, riid, out);
	errors_Release(&self->face);
	return status;
}

HRESULT report(HRESULT status, REFIID iid, const WCHAR *text)
{
	ICreateErrorInfo *made;
	IErrorInfo *info;
	if (SUCCEEDED(CreateErrorInfo(&made))) {
		ICreateErrorInfo_SetGUID(made, iid);
		ICreateErrorInfo_SetSource(made, (WCHAR *)L"Microsoft Data Link Library");
		ICreateErrorInfo_SetDescription(made, (WCHAR *)(text ? text : describe(status) ? describe(status) : L""));
		if (SUCCEEDED(ICreateErrorInfo_QueryInterface(made, &IID_IErrorInfo, (void **)&info))) {
			SetErrorInfo(0, info);
			IErrorInfo_Release(info);
		}
		ICreateErrorInfo_Release(made);
	}
	return status;
}
