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

static SQLRETURN allocate_statement(connection *line, SQLHANDLE *out)
{
	statement *self;
	SQLRETURN result;
	if (!line->connected)
		return fail(&line->base, NOT_CONNECTED);
	if (!(self = make_handle(SQL_HANDLE_STMT, sizeof *self)))
		return fail(&line->base, NO_MEMORY);
	self->line = line;
	self->base.driver = line->base.driver;
	result = allocate_real(line->base.driver, SQL_HANDLE_STMT, line->base.real, &self->base.real);
	if (!SQL_SUCCEEDED(result)) {
		end_handle(&self->base);
		return leave(&line->base, result);
	}
	EnterCriticalSection(&list_lock);
	self->next = line->statements;
	line->statements = self;
	LeaveCriticalSection(&list_lock);
	*out = self;
	return leave(&line->base, result);
}

static descriptor *add_descriptor(connection *line, SQLHANDLE real, BOOL owned)
{
	descriptor *const self = make_handle(SQL_HANDLE_DESC, sizeof *self);
	if (!self)
		return NULL;
	self->line = line;
	self->owned = owned;
	self->base.driver = line->base.driver;
	self->base.real = real;
	EnterCriticalSection(&list_lock);
	self->next = line->descriptors;
	line->descriptors = self;
	LeaveCriticalSection(&list_lock);
	return self;
}

static void end_descriptor(descriptor *self)
{
	descriptor **link;
	EnterCriticalSection(&list_lock);
	for (link = &self->line->descriptors; *link && *link != self; link = &(*link)->next)
		;
	if (*link)
		*link = self->next;
	LeaveCriticalSection(&list_lock);
	end_handle(&self->base);
}

/* The program's handle for a descriptor that the driver calls `real`. */
descriptor *part_of(statement *self, int which, SQLHANDLE real)
{
	descriptor *one;
	for (one = self->line->descriptors; one; one = one->next)
		if (one->base.real == real)
			return one;
	if (self->parts[which])
		end_descriptor(self->parts[which]);
	return self->parts[which] = add_descriptor(self->line, real, TRUE);
}

static SQLRETURN allocate_descriptor(connection *line, SQLHANDLE *out)
{
	SQLHANDLE real;
	SQLRETURN result;
	if (!line->connected)
		return fail(&line->base, NOT_CONNECTED);
	if (!HAS(line->base.driver, SQLAllocHandle))
		return fail(&line->base, NO_FUNCTION);
	result = allocate_real(line->base.driver, SQL_HANDLE_DESC, line->base.real, &real);
	if (SQL_SUCCEEDED(result) && !(*out = add_descriptor(line, real, FALSE))) {
		free_real(line->base.driver, SQL_HANDLE_DESC, real);
		return fail(&line->base, NO_MEMORY);
	}
	return leave(&line->base, result);
}

static SQLRETURN allocate(SQLSMALLINT kind, SQLHANDLE from, SQLHANDLE *out, SQLUINTEGER version)
{
	handle *const self = kind == SQL_HANDLE_ENV ? NULL : enter(from, kind == SQL_HANDLE_DBC ? SQL_HANDLE_ENV : SQL_HANDLE_DBC);
	if (out)
		*out = SQL_NULL_HANDLE;
	if (kind == SQL_HANDLE_ENV)
		return out ? allocate_environment(out, version) : SQL_ERROR;
	if (!self)
		return SQL_INVALID_HANDLE;
	if (!out)
		return fail(self, BAD_NULL);
	switch (kind) {
	case SQL_HANDLE_DBC: return allocate_connection((environment *)self, out);
	case SQL_HANDLE_STMT: return allocate_statement((connection *)self, out);
	case SQL_HANDLE_DESC: return allocate_descriptor((connection *)self, out);
	}
	return fail(self, BAD_TYPE);
}

SQLRETURN SQL_API SQLAllocHandle(SQLSMALLINT kind, SQLHANDLE from, SQLHANDLE *out) { return allocate(kind, from, out, 0); }

/* The name that programs written for the standard get, which has no version to set. */
SQLRETURN SQL_API SQLAllocHandleStd(SQLSMALLINT kind, SQLHANDLE from, SQLHANDLE *out) { return allocate(kind, from, out, SQL_OV_ODBC3); }

#undef SQLAllocEnv
SQLRETURN SQL_API SQLAllocEnv(SQLHENV *out) { return allocate(SQL_HANDLE_ENV, NULL, out, SQL_OV_ODBC2); }
SQLRETURN SQL_API SQLAllocConnect(SQLHENV from, SQLHDBC *out) { return allocate(SQL_HANDLE_DBC, from, out, 0); }
SQLRETURN SQL_API SQLAllocStmt(SQLHDBC from, SQLHSTMT *out) { return allocate(SQL_HANDLE_STMT, from, out, 0); }

static void forget_statement(statement *self)
{
	int index;
	for (index = 0; index < 4; ++index)
		if (self->parts[index])
			end_descriptor(self->parts[index]);
	end_handle(&self->base);
}

static SQLRETURN free_statement(statement *self)
{
	statement **link;
	const SQLRETURN result = free_real(self->base.driver, SQL_HANDLE_STMT, self->base.real);
	if (!SQL_SUCCEEDED(result))
		return leave(&self->base, result);
	EnterCriticalSection(&list_lock);
	for (link = &self->line->statements; *link && *link != self; link = &(*link)->next)
		;
	if (*link)
		*link = self->next;
	LeaveCriticalSection(&list_lock);
	forget_statement(self);
	return result;
}

/* What a connection leaves behind when it ends; the driver has let go of its own. */
void forget_children(connection *self)
{
	statement *one;
	while ((one = self->statements)) {
		self->statements = one->next;
		forget_statement(one);
	}
	while (self->descriptors)
		end_descriptor(self->descriptors);
}

SQLRETURN SQL_API SQLFreeHandle(SQLSMALLINT kind, SQLHANDLE given)
{
	handle *const self = enter(given, kind);
	SQLRETURN result;
	if (!self)
		return SQL_INVALID_HANDLE;
	switch (kind) {
	case SQL_HANDLE_ENV:
		if (((environment *)self)->connections)
			return fail(self, SEQUENCE);
		break;
	case SQL_HANDLE_DBC: {
		connection *const line = (connection *)self, **link;
		if (line->connected || line->browsing)
			return fail(self, SEQUENCE);
		end_line(line);
		drop_saved(line);
		free_memory(line->trace_file);
		EnterCriticalSection(&list_lock);
		for (link = &line->home->connections; *link != line; link = &(*link)->next)
			;
		*link = line->next;
		LeaveCriticalSection(&list_lock);
		break;
	}
	case SQL_HANDLE_STMT:
		return free_statement((statement *)self);
	case SQL_HANDLE_DESC: {
		if (((descriptor *)self)->owned)
			return fail(self, BAD_ATTRIBUTE);
		result = free_real(self->driver, SQL_HANDLE_DESC, self->real);
		if (SQL_SUCCEEDED(result))
			end_descriptor((descriptor *)self);
		return result;
	}
	}
	end_handle(self);
	return SQL_SUCCESS;
}

SQLRETURN SQL_API SQLFreeEnv(SQLHENV given) { return SQLFreeHandle(SQL_HANDLE_ENV, given); }
SQLRETURN SQL_API SQLFreeConnect(SQLHDBC given) { return SQLFreeHandle(SQL_HANDLE_DBC, given); }

SQLRETURN SQL_API SQLFreeStmt(SQLHSTMT given, SQLUSMALLINT option)
{
	statement *const self = enter_statement(given);
	SQLRETURN result;
	if (!self)
		return SQL_INVALID_HANDLE;
	if (option == SQL_DROP)
		return free_statement(self);
	if (option != SQL_CLOSE && option != SQL_UNBIND && option != SQL_RESET_PARAMS)
		return fail(&self->base, BAD_OPTION);
	if (self->progress == NEEDS_DATA)
		return fail(&self->base, SEQUENCE);
	if (!HAS(self->base.driver, SQLFreeStmt))
		return fail(&self->base, NO_FUNCTION);
	result = CALL(self->base.driver, SQLFreeStmt)(self->base.real, option);
	if (SQL_SUCCEEDED(result) && option == SQL_CLOSE)
		self->progress = self->prepared ? PREPARED : ALLOCATED;
	return leave(&self->base, result);
}

SQLRETURN SQL_API SQLCloseCursor(SQLHSTMT given)
{
	statement *const self = enter_statement(given);
	SQLRETURN result;
	if (!self)
		return SQL_INVALID_HANDLE;
	if (self->progress == NEEDS_DATA)
		return fail(&self->base, SEQUENCE);
	if (self->progress < EXECUTED)
		return fail(&self->base, BAD_CURSOR_STATE);
	if (HAS(self->base.driver, SQLCloseCursor))
		result = CALL(self->base.driver, SQLCloseCursor)(self->base.real);
	else if (HAS(self->base.driver, SQLFreeStmt))
		result = CALL(self->base.driver, SQLFreeStmt)(self->base.real, SQL_CLOSE);
	else
		return fail(&self->base, NO_FUNCTION);
	if (SQL_SUCCEEDED(result))
		self->progress = self->prepared ? PREPARED : ALLOCATED;
	return leave(&self->base, result);
}
