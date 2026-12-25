/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msdasql component: a statement of ODBC and what its parameters leave behind. */
#include "provider.h"

HRESULT create_statement(session *owner, statement **out)
{
	statement *const self = allocate(sizeof *self);
	*out = NULL;
	if (!self)
		return E_OUTOFMEMORY;
	if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_STMT, owner->owner->connection, &self->handle))) {
		release_memory(self);
		return fail(SQL_HANDLE_DBC, owner->owner->connection, &IID_IDBCreateCommand);
	}
	self->references = 1;
	self->owner = owner;
	session_add(owner);
	*out = self;
	return S_OK;
}

void statement_add(statement *self) { InterlockedIncrement(&self->references); }

SQLRETURN statement_run(statement *self, const WCHAR *words)
{
	WCHAR *const own = words ? copy_text(words) : NULL;
	release_memory(self->words);
	self->words = own;
	self->repeatable = !words || own;
	return words ? SQLExecDirectW(self->handle, (SQLWCHAR *)words, SQL_NTS) : SQLExecute(self->handle);
}

HRESULT statement_again(statement *self, REFIID iid)
{
	SQLRETURN result;
	if (!self->repeatable)
		return DB_E_CANNOTRESTART;
	SQLFreeStmt(self->handle, SQL_CLOSE);
	self->finished = FALSE;
	result = self->words ? SQLExecDirectW(self->handle, self->words, SQL_NTS) : SQLExecute(self->handle);
	return SQL_SUCCEEDED(result) ? DB_S_COMMANDREEXECUTED : fail(SQL_HANDLE_STMT, self->handle, iid);
}

void statement_drop(statement *self)
{
	if (!self || InterlockedDecrement(&self->references))
		return;
	/* What comes out of a procedure is there after its last result. */
	while (self->caller_data && !self->finished && statement_more(self))
		;
	SQLFreeHandle(SQL_HANDLE_STMT, self->handle);
	free_parameters(self);
	release_memory(self->words);
	session_drop(self->owner);
	release_memory(self);
}

void free_parameters(statement *self)
{
	int index;
	for (index = 0; index < self->parameter_count; ++index)
		release_memory(self->parameters[index].data);
	release_memory(self->parameters);
	release_memory(self->bindings);
	self->parameters = NULL;
	self->bindings = NULL;
	self->parameter_count = 0;
	self->caller_data = NULL;
}

void statement_outputs(statement *self)
{
	int index;
	for (index = 0; self->caller_data && index < self->parameter_count; ++index) {
		const parameter *const from = self->parameters + index;
		if (!from->binding || from->direction == SQL_PARAM_INPUT)
			continue;
		if (from->type == DBTYPE_BOOL) {
			const VARIANT_BOOL value = *(BYTE *)from->data ? VARIANT_TRUE : VARIANT_FALSE;
			bind_value(from->binding, self->caller_data, DBTYPE_BOOL, &value, sizeof value, from->length == SQL_NULL_DATA);
		} else {
			bind_value(from->binding, self->caller_data, from->type, from->data, from->length < 0 ? 0 : (DBLENGTH)min(from->length, from->room),
				from->length == SQL_NULL_DATA);
		}
	}
}

BOOL statement_more(statement *self)
{
	const SQLRETURN result = self->finished ? SQL_NO_DATA : SQLMoreResults(self->handle);
	self->repeatable = FALSE;
	self->broken = result != SQL_NO_DATA && !SQL_SUCCEEDED(result);
	if (SQL_SUCCEEDED(result))
		return TRUE;
	if (!self->finished) {
		self->finished = TRUE;
		statement_outputs(self);
		self->caller_data = NULL;
	}
	return FALSE;
}
