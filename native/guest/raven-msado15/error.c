/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: errors. Those of ADO itself go to the caller; those of a provider fill the Errors of the connection as well. */
#include "ado.h"

static const struct {
	LONG status;
	const WCHAR *text;
} texts[] = {
	{adErrInvalidArgument, L"Arguments are of the wrong type, are out of acceptable range, or are in conflict with one another."},
	{adErrOpeningFile, L"File could not be opened."}, {adErrReadFile, L"File could not be read."}, {adErrWriteFile, L"Write to file failed."},
	{adErrNoCurrentRecord, L"Either BOF or EOF is True, or the current record has been deleted. Requested operation requires a current record."},
	{adErrIllegalOperation, L"Operation is not allowed in this context."},
	{adErrInTransaction, L"Connection object cannot be explicitly closed while in a transaction."},
	{adErrFeatureNotAvailable, L"Current Recordset does not support this operation, or the provider does not have it."},
	{adErrItemNotFound, L"Item cannot be found in the collection corresponding to the requested name or ordinal."},
	{adErrObjectInCollection, L"Object is already in collection. Cannot append."}, {adErrObjectNotSet, L"Object is no longer valid."},
	{adErrDataConversion, L"Application uses a value of the wrong type for the current operation."},
	{adErrObjectClosed, L"Operation is not allowed when the object is closed."}, {adErrObjectOpen, L"Operation is not allowed when the object is open."},
	{adErrProviderNotFound, L"Provider cannot be found. It may not be properly installed."},
	{adErrBoundToCommand, L"The ActiveConnection property of a Recordset object, which has a Command object as its source, cannot be changed."},
	{adErrInvalidParamInfo, L"Parameter object is improperly defined. Inconsistent or incomplete information was provided."},
	{adErrInvalidConnection, L"The connection cannot be used to perform this operation. It is either closed or invalid in this context."},
	{adErrOperationCancelled, L"Operation was cancelled."}, {adErrInvalidTransaction, L"Coordinating transaction is invalid or has not started."},
	{adErrCantConvertvalue, L"Data value cannot be converted for reasons other than sign mismatch or data overflow."},
	{adErrResourceExists, L"The object named already exists."}, {adErrInvalidURL, L"The URL contains invalid characters."},
	{adErrPropNotSettable, L"The property cannot be set."}, {adErrPropInvalidValue, L"The value of the property is not valid."},
	{DB_E_CONCURRENCYVIOLATION, L"Row cannot be located for updating. Some values may have been changed since it was last read."},
	{HRESULT_FROM_WIN32(ERROR_FILE_EXISTS), L"File already exists."}, {DB_E_NOCOMMAND, L"Command text was not set for the command object."},
	{DB_E_BADBOOKMARK, L"Invalid bookmark."}, {DB_E_DELETEDROW, L"The row was deleted."},
	{DB_E_ERRORSOCCURRED, L"Multiple-step operation generated errors. Check each status value."},
	{adErrDataOverflow, L"Data value is too large to be represented by the field data type."},
	{DB_E_CANTFETCHBACKWARDS, L"Rowset does not support fetching backward."},
};

HRESULT fail(HRESULT status)
{
	const WCHAR *text = NULL;
	ICreateErrorInfo *made;
	IErrorInfo *info;
	int index;
	for (index = 0; index < (int)ARRAYSIZE(texts); ++index)
		if (texts[index].status == status)
			text = texts[index].text;
	if (text && SUCCEEDED(CreateErrorInfo(&made))) {
		ICreateErrorInfo_SetSource(made, (WCHAR *)L"ADODB");
		ICreateErrorInfo_SetDescription(made, (WCHAR *)text);
		ICreateErrorInfo_SetGUID(made, &IID__ADO);
		if (SUCCEEDED(ICreateErrorInfo_QueryInterface(made, &IID_IErrorInfo, (void **)&info))) {
			SetErrorInfo(0, info);
			IErrorInfo_Release(info);
		}
		ICreateErrorInfo_Release(made);
	}
	return status;
}

typedef struct {
	object base;
	HRESULT number;
	BSTR source, description, state, help;
	LONG native;
	DWORD topic;
} problem;

static void problem_end(object *base)
{
	problem *const self = (problem *)base;
	SysFreeString(self->source);
	SysFreeString(self->description);
	SysFreeString(self->state);
	SysFreeString(self->help);
	release_memory(self);
}

static const WCHAR *problem_called(const object *base) { return NULL; }

static const kind problem_kind = {"Error", {&IID_Error}, problem_end, NULL, -1, problem_called};

static HRESULT give_text(BSTR from, BSTR *out)
{
	if (!out)
		return E_POINTER;
	return (*out = text_of(from)) ? S_OK : E_OUTOFMEMORY;
}

static HRESULT give_number(long from, long *out)
{
	if (!out)
		return E_POINTER;
	*out = from;
	return S_OK;
}

static HRESULT WINAPI problem_get_Number(ADOError *face, long *out) { return give_number(((problem *)face)->number, out); }
