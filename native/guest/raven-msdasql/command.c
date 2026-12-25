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
