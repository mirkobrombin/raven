/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msdasql component: commands. */
#include "provider.h"

typedef struct {
	ICommandText text;
	ICommandProperties properties;
	ICommandPrepare preparer;
	ICommandWithParameters parameters;
	IAccessor accessors;
	IColumnsInfo columns_info;
	IConvertType converts;
	ISupportErrorInfo support;
	LONG references;
	session *owner;
	WCHAR *words;
	bag values;
	accessor_list bindings;
	declaration_list declared;
	/* The statement that was prepared, and the one that runs, for a thread that cancels it. */
	statement *prepared, *running;
	CRITICAL_SECTION lock;
} command;

static HRESULT command_query(command *self, REFIID riid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_ICommand) || IsEqualGUID(riid, &IID_ICommandText) ? (void *)&self->text :
		IsEqualGUID(riid, &IID_ICommandProperties) ? (void *)&self->properties : IsEqualGUID(riid, &IID_ICommandPrepare) ? (void *)&self->preparer :
		IsEqualGUID(riid, &IID_ICommandWithParameters) ? (void *)&self->parameters : IsEqualGUID(riid, &IID_IAccessor) ? (void *)&self->accessors :
		IsEqualGUID(riid, &IID_IColumnsInfo) ? (void *)&self->columns_info : IsEqualGUID(riid, &IID_IConvertType) ? (void *)&self->converts :
		IsEqualGUID(riid, &IID_ISupportErrorInfo) ? (void *)&self->support : NULL;
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&self->references);
	return S_OK;
}

static ULONG command_add(command *self) { return InterlockedIncrement(&self->references); }

static ULONG command_drop(command *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	statement_drop(self->prepared);
	clear_declarations(&self->declared);
	accessor_clear(&self->bindings);
	bag_end(&self->values);
	release_memory(self->words);
	session_drop(self->owner);
	DeleteCriticalSection(&self->lock);
	release_memory(self);
	InterlockedDecrement(&objects);
	return 0;
}

FACE(command, text, ICommandText)
FACE(command, properties, ICommandProperties)
FACE(command, preparer, ICommandPrepare)
FACE(command, parameters, ICommandWithParameters)
FACE(command, accessors, IAccessor)
FACE(command, columns_info, IColumnsInfo)
FACE(command, converts, IConvertType)
FACE(command, support, ISupportErrorInfo)

static HRESULT WINAPI text_Cancel(ICommandText *face)
{
	command *const self = CONTAINING_RECORD(face, command, text);
	HRESULT status = S_OK;
	EnterCriticalSection(&self->lock);
	if (self->running && !SQL_SUCCEEDED(SQLCancel(self->running->handle)))
		status = DB_E_CANTCANCEL;
	LeaveCriticalSection(&self->lock);
	return status;
}

static void set_running(command *self, statement *which)
{
	EnterCriticalSection(&self->lock);
	self->running = which;
	LeaveCriticalSection(&self->lock);
}

/* What the properties ask of the statement; one a driver does not have stays as it is. */
static void set_attributes(const command *self, const statement *into)
{
	const LONG seconds = bag_number(&self->values, &DBPROPSET_ROWSET, DBPROP_COMMANDTIMEOUT, 0);
	const LONG most = bag_number(&self->values, &DBPROPSET_ROWSET, DBPROP_MAXROWS, 0);
	SQLSetStmtAttrW(into->handle, SQL_ATTR_QUERY_TIMEOUT, (SQLPOINTER)(LONG_PTR)seconds, 0);
	if (most)
		SQLSetStmtAttrW(into->handle, SQL_ATTR_MAX_ROWS, (SQLPOINTER)(LONG_PTR)most, 0);
}

/* The prepared statement when no result of it is in use any more, or a new one. */
static HRESULT statement_to_run(command *self, statement **out)
{
	HRESULT status;
	if (self->prepared && self->prepared->references == 1) {
		SQLFreeStmt(self->prepared->handle, SQL_CLOSE);
		self->prepared->finished = FALSE;
		statement_add(*out = self->prepared);
		return S_OK;
	}
	if (SUCCEEDED(status = create_statement(self->owner, out)))
		set_attributes(self, *out);
	return status;
}

static HRESULT WINAPI text_Execute(ICommandText *face, IUnknown *outer, REFIID riid, DBPARAMS *parameters, DBROWCOUNT *affected, IUnknown **out)
{
	command *const self = CONTAINING_RECORD(face, command, text);
	const BOOL rows_wanted = out && !IsEqualGUID(riid, &IID_NULL);
	const DB_UPARAMS sets = parameters && parameters->pData && parameters->cParamSets ? parameters->cParamSets : 1;
	const accessor *given = NULL;
	DBROWCOUNT total = 0;
	DBLENGTH row_size = 0;
	statement *from;
	HRESULT status;
	DB_UPARAMS set;
	if (out)
		*out = NULL;
	if (affected)
		*affected = DB_COUNTUNAVAILABLE;
	if (outer)
		return DB_E_NOAGGREGATION;
	if (!self->words)
		return DB_E_NOCOMMAND;
	if (parameters && parameters->pData) {
		DBCOUNTITEM index;
		if (!(given = accessor_find(&self->bindings, parameters->hAccessor)))
			return DB_E_BADACCESSORHANDLE;
		if (!(given->flags & DBACCESSOR_PARAMETERDATA))
			return DB_E_BADACCESSORTYPE;
		/* Sets of parameters follow one another, each as long as its accessor reaches. */
		for (index = 0; index < given->count; ++index) {
			const DBBINDING *const each = given->bindings + index;
			row_size = max(row_size, each->dwPart & DBPART_VALUE ? each->obValue + (each->wType & DBTYPE_BYREF ? sizeof(void *) : each->cbMaxLen) : 0);
			row_size = max(row_size, each->dwPart & DBPART_LENGTH ? each->obLength + sizeof(DBLENGTH) : 0);
			row_size = max(row_size, each->dwPart & DBPART_STATUS ? each->obStatus + sizeof(DBSTATUS) : 0);
		}
		row_size = (row_size + 7) & ~(DBLENGTH)7;
		if (sets > 1 && rows_wanted && !IsEqualGUID(riid, &IID_IMultipleResults))
			return DB_E_MULTIPLESTORAGE;
	}
	if (FAILED(status = statement_to_run(self, &from)))
		return status;
	for (set = 0; set < sets && SUCCEEDED(status); ++set) {
		SQLRETURN result;
		SQLLEN count = -1;
		if (set) {
			while (statement_more(from))
				;
			SQLFreeStmt(from->handle, SQL_CLOSE);
			from->finished = FALSE;
		}
		if (FAILED(status = bind_parameters(from, &self->declared, given, given ? (BYTE *)parameters->pData + set * row_size : NULL)))
			break;
		set_running(self, from);
		result = statement_run(from, from == self->prepared ? NULL : self->words);
		set_running(self, NULL);
		/* A command that changes no row answers so. */
		if (result == SQL_NO_DATA) {
			count = 0;
		} else if (!SQL_SUCCEEDED(result)) {
			status = fail(SQL_HANDLE_STMT, from->handle, &IID_ICommand);
			break;
		} else {
			SQLRowCount(from->handle, &count);
		}
		total = count < 0 || total < 0 ? DB_COUNTUNAVAILABLE : total + count;
		statement_outputs(from);
	}
	if (SUCCEEDED(status) && affected)
		*affected = total;
	if (SUCCEEDED(status) && rows_wanted)
		status = IsEqualGUID(riid, &IID_IMultipleResults) ? create_results(self->owner, (IUnknown *)&self->text, from, &self->values, riid, out) :
			statement_rowset(self->owner, (IUnknown *)&self->text, from, &self->values, riid, out);
	if (FAILED(status))
		from->caller_data = NULL;
	statement_drop(from);
	return status;
}

static HRESULT WINAPI text_GetDBSession(ICommandText *face, REFIID riid, IUnknown **out)
{
	return session_query(CONTAINING_RECORD(face, command, text)->owner, riid, (void **)out);
}
