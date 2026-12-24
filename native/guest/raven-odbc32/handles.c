/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven odbc32 component: environments, connections, statements and descriptors. */
#include "manager.h"

void *enter(SQLHANDLE given, SQLSMALLINT kind)
{
	handle *const self = given;
	if (!self || self->mark != HANDLE_MARK || self->kind != kind)
		return NULL;
	clear_notes(self);
	return self;
}

connection *enter_line(SQLHANDLE given) { return enter(given, SQL_HANDLE_DBC); }
statement *enter_statement(SQLHANDLE given) { return enter(given, SQL_HANDLE_STMT); }
descriptor *enter_descriptor(SQLHANDLE given) { return enter(given, SQL_HANDLE_DESC); }

static void *make_handle(SQLSMALLINT kind, SIZE_T size)
{
	handle *const self = take_memory(size);
	if (self) {
		self->mark = HANDLE_MARK;
		self->kind = kind;
	}
	return self;
}

static void end_handle(handle *self)
{
	clear_notes(self);
	self->mark = 0;
	free_memory(self);
}

SQLRETURN allocate_real(driver *what, SQLSMALLINT kind, SQLHANDLE from, SQLHANDLE *out)
{
	*out = SQL_NULL_HANDLE;
	if (HAS(what, SQLAllocHandle))
		return CALL(what, SQLAllocHandle)(kind, from, out);
	if (kind == SQL_HANDLE_ENV && HAS(what, SQLAllocEnv))
		return CALL(what, SQLAllocEnv)(out);
	if (kind == SQL_HANDLE_DBC && HAS(what, SQLAllocConnect))
		return CALL(what, SQLAllocConnect)(from, out);
	if (kind == SQL_HANDLE_STMT && HAS(what, SQLAllocStmt))
		return CALL(what, SQLAllocStmt)(from, out);
	return SQL_ERROR;
}

SQLRETURN free_real(driver *what, SQLSMALLINT kind, SQLHANDLE real)
{
	if (HAS(what, SQLFreeHandle))
		return CALL(what, SQLFreeHandle)(kind, real);
	if (kind == SQL_HANDLE_ENV && HAS(what, SQLFreeEnv))
		return CALL(what, SQLFreeEnv)(real);
	if (kind == SQL_HANDLE_DBC && HAS(what, SQLFreeConnect))
		return CALL(what, SQLFreeConnect)(real);
	if (kind == SQL_HANDLE_STMT && HAS(what, SQLFreeStmt))
		return CALL(what, SQLFreeStmt)(real, SQL_DROP);
	return SQL_ERROR;
}

static SQLRETURN allocate_environment(SQLHANDLE *out, SQLUINTEGER version)
{
	environment *const self = make_handle(SQL_HANDLE_ENV, sizeof *self);
	if (!self)
		return SQL_ERROR;
	self->version = version;
	*out = self;
	return SQL_SUCCESS;
}

static SQLRETURN allocate_connection(environment *home, SQLHANDLE *out)
{
	connection *self;
	if (!home->version)
		return fail(&home->base, BAD_VERSION);
	if (!(self = make_handle(SQL_HANDLE_DBC, sizeof *self)))
		return fail(&home->base, NO_MEMORY);
	self->home = home;
	self->cursors = SQL_CUR_USE_DRIVER;
	EnterCriticalSection(&list_lock);
	self->next = home->connections;
	home->connections = self;
	LeaveCriticalSection(&list_lock);
	*out = self;
	return leave(&home->base, SQL_SUCCESS);
}
