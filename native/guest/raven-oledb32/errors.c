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
