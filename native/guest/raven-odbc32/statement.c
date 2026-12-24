/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven odbc32 component: what statements do, which the driver does; the manager knows which call may follow which. */
#include "manager.h"

statement *enter_idle(SQLHSTMT given, SQLRETURN *refused)
{
	statement *const self = enter_statement(given);
	*refused = SQL_INVALID_HANDLE;
	if (self && self->progress == NEEDS_DATA) {
		*refused = fail(&self->base, SEQUENCE);
		return NULL;
	}
	return self;
}

static statement *enter_executed(SQLHSTMT given, SQLRETURN *refused)
{
	statement *const self = enter_idle(given, refused);
	if (self && self->progress < EXECUTED) {
		*refused = fail(&self->base, SEQUENCE);
		return NULL;
	}
	return self;
}

SQLRETURN leave_executed(statement *self, SQLRETURN result)
{
	if (result == SQL_NEED_DATA)
		self->progress = NEEDS_DATA;
	else if (SQL_SUCCEEDED(result) || result == SQL_NO_DATA)
		self->progress = EXECUTED;
	else if (result != SQL_STILL_EXECUTING)
		self->progress = self->prepared ? PREPARED : ALLOCATED;
	return leave(&self->base, result);
}

/* A call that goes on to the driver as it is: `enter` says when it may come. */
#define PASS(name, enter, parameters, arguments) \
SQLRETURN SQL_API name parameters \
{ \
	SQLRETURN refused; \
	statement *const self = enter(given, &refused); \
	if (!self) \
		return refused; \
	if (!HAS(self->base.driver, name)) \
		return fail(&self->base, NO_FUNCTION); \
	return leave(&self->base, CALL(self->base.driver, name) arguments); \
}

static statement *enter_known(SQLHSTMT given, SQLRETURN *refused)
{
	statement *const self = enter_idle(given, refused);
	if (self && self->progress == ALLOCATED) {
		*refused = fail(&self->base, SEQUENCE);
		return NULL;
	}
	return self;
}

PASS(SQLBindCol, enter_idle, (SQLHSTMT given, SQLUSMALLINT column, SQLSMALLINT type, SQLPOINTER value, SQLLEN room, SQLLEN *length),
	(self->base.real, column, type, value, room, length))
PASS(SQLNumParams, enter_known, (SQLHSTMT given, SQLSMALLINT *count), (self->base.real, count))
PASS(SQLNumResultCols, enter_known, (SQLHSTMT given, SQLSMALLINT *count), (self->base.real, count))
PASS(SQLDescribeParam, enter_known, (SQLHSTMT given, SQLUSMALLINT number, SQLSMALLINT *type, SQLULEN *size, SQLSMALLINT *digits, SQLSMALLINT *nullable),
	(self->base.real, number, type, size, digits, nullable))
PASS(SQLRowCount, enter_executed, (SQLHSTMT given, SQLLEN *count), (self->base.real, count))
PASS(SQLGetData, enter_executed, (SQLHSTMT given, SQLUSMALLINT column, SQLSMALLINT type, SQLPOINTER value, SQLLEN room, SQLLEN *length),
	(self->base.real, column, type, value, room, length))
PASS(SQLSetPos, enter_executed, (SQLHSTMT given, SQLSETPOSIROW row, SQLUSMALLINT operation, SQLUSMALLINT lock), (self->base.real, row, operation, lock))
PASS(SQLBulkOperations, enter_executed, (SQLHSTMT given, SQLSMALLINT operation), (self->base.real, operation))

static SQLRETURN bind_parameter(SQLHSTMT given, SQLUSMALLINT number, SQLSMALLINT way, SQLSMALLINT type, SQLSMALLINT sql_type, SQLULEN size, SQLSMALLINT digits,
	SQLPOINTER value, SQLLEN room, SQLLEN *length)
{
	SQLRETURN refused;
	statement *const self = enter_idle(given, &refused);
	if (!self)
		return refused;
	if (!number)
		return fail(&self->base, BAD_INDEX);
	if (!HAS(self->base.driver, SQLBindParameter)) {
		if (HAS(self->base.driver, SQLBindParam) && way == SQL_PARAM_INPUT)
			return leave(&self->base, CALL(self->base.driver, SQLBindParam)(self->base.real, number, type, sql_type, size, digits, value, length));
		return fail(&self->base, NO_FUNCTION);
	}
	return leave(&self->base, CALL(self->base.driver, SQLBindParameter)(self->base.real, number, way, type, sql_type, size, digits, value, room, length));
}

SQLRETURN SQL_API SQLBindParameter(SQLHSTMT given, SQLUSMALLINT number, SQLSMALLINT way, SQLSMALLINT type, SQLSMALLINT sql_type, SQLULEN size, SQLSMALLINT digits,
	SQLPOINTER value, SQLLEN room, SQLLEN *length)
{
	return bind_parameter(given, number, way, type, sql_type, size, digits, value, room, length);
}
