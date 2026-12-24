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

SQLRETURN SQL_API SQLBindParam(SQLHSTMT given, SQLUSMALLINT number, SQLSMALLINT type, SQLSMALLINT sql_type, SQLULEN size, SQLSMALLINT digits, SQLPOINTER value,
	SQLLEN *length)
{
	return bind_parameter(given, number, SQL_PARAM_INPUT, type, sql_type, size, digits, value, 0, length);
}

SQLRETURN SQL_API SQLSetParam(SQLHSTMT given, SQLUSMALLINT number, SQLSMALLINT type, SQLSMALLINT sql_type, SQLULEN size, SQLSMALLINT digits, SQLPOINTER value,
	SQLLEN *length)
{
	return bind_parameter(given, number, SQL_PARAM_INPUT_OUTPUT, type, sql_type, size, digits, value, SQL_SETPARAM_VALUE_MAX, length);
}

SQLRETURN SQL_API SQLExecute(SQLHSTMT given)
{
	SQLRETURN refused;
	statement *const self = enter_idle(given, &refused);
	if (!self)
		return refused;
	if (!self->prepared)
		return fail(&self->base, SEQUENCE);
	if (!HAS(self->base.driver, SQLExecute))
		return fail(&self->base, NO_FUNCTION);
	return leave_executed(self, CALL(self->base.driver, SQLExecute)(self->base.real));
}

static SQLRETURN send_statement(SQLHSTMT given, const void *text, SQLINTEGER length, BOOL direct, BOOL wide)
{
	SQLRETURN result;
	statement *const self = enter_idle(given, &result);
	driver *what;
	passed in;
	BOOL driver_wide;
	if (!self)
		return result;
	if (!text)
		return fail(&self->base, BAD_NULL);
	if (length <= 0 && length != SQL_NTS)
		return fail(&self->base, BAD_LENGTH);
	what = self->base.driver;
	driver_wide = direct ? HAS_WIDE(what, SQLExecDirect) : HAS_WIDE(what, SQLPrepare);
	if (!driver_wide && !(direct ? HAS(what, SQLExecDirect) : HAS(what, SQLPrepare)))
		return fail(&self->base, NO_FUNCTION);
	if (!pass_text(&in, text, length, wide, driver_wide))
		return fail(&self->base, NO_MEMORY);
	if (direct)
		result = driver_wide ? CALL_WIDE(what, SQLExecDirect)(self->base.real, in.text, in.length) : CALL(what, SQLExecDirect)(self->base.real, in.text, in.length);
	else
		result = driver_wide ? CALL_WIDE(what, SQLPrepare)(self->base.real, in.text, in.length) : CALL(what, SQLPrepare)(self->base.real, in.text, in.length);
	drop_text(&in);
	if (direct) {
		if (result != SQL_STILL_EXECUTING)
			self->prepared = FALSE;
		return leave_executed(self, result);
	}
	if (result != SQL_STILL_EXECUTING) {
		self->prepared = SQL_SUCCEEDED(result);
		self->progress = self->prepared ? PREPARED : ALLOCATED;
	}
	return leave(&self->base, result);
}

SQLRETURN SQL_API SQLExecDirect(SQLHSTMT given, SQLCHAR *text, SQLINTEGER length) { return send_statement(given, text, length, TRUE, FALSE); }
SQLRETURN SQL_API SQLExecDirectW(SQLHSTMT given, SQLWCHAR *text, SQLINTEGER length) { return send_statement(given, text, length, TRUE, TRUE); }
SQLRETURN SQL_API SQLPrepare(SQLHSTMT given, SQLCHAR *text, SQLINTEGER length) { return send_statement(given, text, length, FALSE, FALSE); }
SQLRETURN SQL_API SQLPrepareW(SQLHSTMT given, SQLWCHAR *text, SQLINTEGER length) { return send_statement(given, text, length, FALSE, TRUE); }

static SQLRETURN leave_fetched(statement *self, SQLRETURN result)
{
	if (SQL_SUCCEEDED(result))
		self->progress = FETCHED;
	return leave(&self->base, result);
}

static SQLRETURN extended_fetch(statement *self, SQLUSMALLINT way, SQLLEN row, SQLULEN *count, SQLUSMALLINT *states)
{
	if (!HAS(self->base.driver, SQLExtendedFetch))
		return fail(&self->base, NO_FUNCTION);
	return leave_fetched(self, CALL(self->base.driver, SQLExtendedFetch)(self->base.real, way, row, count, states));
}

/* The fetch of ODBC 3 with a driver of ODBC 2, whose only fetch of several rows wants the counts and the states with it. */
static SQLRETURN fetch_as_old(statement *self, SQLSMALLINT way, SQLLEN row)
{
	SQLUSMALLINT *const states = self->states ? self->states : take_memory(max(self->rowset, 1) * sizeof(SQLUSMALLINT));
	SQLULEN count = 0;
	SQLRETURN result;
	if (!states)
		return fail(&self->base, NO_MEMORY);
	result = extended_fetch(self, (SQLUSMALLINT)way, row, &count, states);
	if (self->fetched && (SQL_SUCCEEDED(result) || result == SQL_NO_DATA))
		*self->fetched = result == SQL_NO_DATA ? 0 : count;
	if (states != self->states)
		free_memory(states);
	return result;
}

SQLRETURN SQL_API SQLFetch(SQLHSTMT given)
{
	SQLRETURN refused;
	statement *const self = enter_executed(given, &refused);
	if (!self)
		return refused;
	if (!HAS(self->base.driver, SQLFetchScroll) && HAS(self->base.driver, SQLExtendedFetch) && (self->rowset > 1 || self->fetched || self->states))
		return fetch_as_old(self, SQL_FETCH_NEXT, 0);
	if (!HAS(self->base.driver, SQLFetch))
		return fail(&self->base, NO_FUNCTION);
	return leave_fetched(self, CALL(self->base.driver, SQLFetch)(self->base.real));
}

SQLRETURN SQL_API SQLFetchScroll(SQLHSTMT given, SQLSMALLINT way, SQLLEN row)
{
	SQLRETURN refused;
	statement *const self = enter_executed(given, &refused);
	if (!self)
		return refused;
	if (way != SQL_FETCH_BOOKMARK && (way < SQL_FETCH_NEXT || way > SQL_FETCH_RELATIVE))
		return fail(&self->base, BAD_FETCH);
	if (HAS(self->base.driver, SQLFetchScroll))
		return leave_fetched(self, CALL(self->base.driver, SQLFetchScroll)(self->base.real, way, row));
	if (!HAS(self->base.driver, SQLExtendedFetch) && way == SQL_FETCH_NEXT)
		return SQLFetch(given);
	return fetch_as_old(self, way, row);
}

SQLRETURN SQL_API SQLExtendedFetch(SQLHSTMT given, SQLUSMALLINT way, SQLLEN row, SQLULEN *count, SQLUSMALLINT *states)
{
	SQLRETURN refused;
	statement *const self = enter_executed(given, &refused);
	return self ? extended_fetch(self, way, row, count, states) : refused;
}

SQLRETURN SQL_API SQLMoreResults(SQLHSTMT given)
{
	SQLRETURN result;
	statement *const self = enter_idle(given, &result);
	if (!self)
		return result;
	if (self->progress < EXECUTED)
		return leave(&self->base, SQL_NO_DATA);
	if (!HAS(self->base.driver, SQLMoreResults))
		return fail(&self->base, NO_FUNCTION);
	result = CALL(self->base.driver, SQLMoreResults)(self->base.real);
	if (result == SQL_NO_DATA)
		self->progress = self->prepared ? PREPARED : ALLOCATED;
	else if (result == SQL_NEED_DATA || SQL_SUCCEEDED(result))
		self->progress = result == SQL_NEED_DATA ? NEEDS_DATA : EXECUTED;
	return leave(&self->base, result);
}

static statement *enter_needing(SQLHSTMT given, SQLRETURN *refused)
{
	statement *const self = enter_statement(given);
	*refused = SQL_INVALID_HANDLE;
	if (self && self->progress != NEEDS_DATA) {
		*refused = fail(&self->base, SEQUENCE);
		return NULL;
	}
	return self;
}

SQLRETURN SQL_API SQLParamData(SQLHSTMT given, SQLPOINTER *value)
{
	SQLRETURN refused;
	statement *const self = enter_needing(given, &refused);
	if (!self)
		return refused;
	if (!HAS(self->base.driver, SQLParamData))
		return fail(&self->base, NO_FUNCTION);
	return leave_executed(self, CALL(self->base.driver, SQLParamData)(self->base.real, value));
}

PASS(SQLPutData, enter_needing, (SQLHSTMT given, SQLPOINTER data, SQLLEN length), (self->base.real, data, length))

/* Another thread may cancel while a call is on its way, so nothing of that call is touched before the driver has answered. */
SQLRETURN SQL_API SQLCancel(SQLHSTMT given)
{
	statement *const self = given;
	SQLRETURN result;
	if (!self || self->base.mark != HANDLE_MARK || self->base.kind != SQL_HANDLE_STMT)
		return SQL_INVALID_HANDLE;
	if (!HAS(self->base.driver, SQLCancel))
		return fail(&self->base, NO_FUNCTION);
	result = CALL(self->base.driver, SQLCancel)(self->base.real);
	if (SQL_SUCCEEDED(result) && self->progress == NEEDS_DATA)
		self->progress = self->prepared ? PREPARED : ALLOCATED;
	return result;
}

SQLRETURN SQL_API SQLCancelHandle(SQLSMALLINT kind, SQLHANDLE given)
{
	handle *const self = given;
	if (kind == SQL_HANDLE_STMT)
		return SQLCancel(given);
	if (!self || self->mark != HANDLE_MARK || self->kind != kind)
		return SQL_INVALID_HANDLE;
	if (kind != SQL_HANDLE_DBC)
		return fail(self, BAD_TYPE);
	if (!self->driver)
		return fail(self, SEQUENCE);
	if (!HAS(self->driver, SQLCancelHandle))
		return fail(self, NO_FUNCTION);
	return CALL(self->driver, SQLCancelHandle)(kind, self->real);
}

SQLRETURN SQL_API SQLCompleteAsync(SQLSMALLINT kind, SQLHANDLE given, RETCODE *result)
{
	handle *const self = enter(given, kind);
	if (!self)
		return SQL_INVALID_HANDLE;
	if (kind != SQL_HANDLE_DBC && kind != SQL_HANDLE_STMT)
		return fail(self, BAD_TYPE);
	if (!result)
		return fail(self, BAD_NULL);
	if (!self->driver || !HAS(self->driver, SQLCompleteAsync))
		return fail(self, NO_FUNCTION);
	return leave(self, CALL(self->driver, SQLCompleteAsync)(kind, self->real, result));
}

/* ---- transactions ---- */

static SQLRETURN end_transaction(connection *self, SQLSMALLINT how)
{
	driver *const what = self->base.driver;
	if (HAS(what, SQLEndTran))
		return leave(&self->base, CALL(what, SQLEndTran)(SQL_HANDLE_DBC, self->base.real, how));
	if (HAS(what, SQLTransact))
		return leave(&self->base, CALL(what, SQLTransact)(SQL_NULL_HENV, self->base.real, (SQLUSMALLINT)how));
	return fail(&self->base, NO_FUNCTION);
}

SQLRETURN SQL_API SQLEndTran(SQLSMALLINT kind, SQLHANDLE given, SQLSMALLINT how)
{
	handle *const self = enter(given, kind);
	SQLRETURN result = SQL_SUCCESS;
	connection *line;
	if (!self)
		return SQL_INVALID_HANDLE;
	if (how != SQL_COMMIT && how != SQL_ROLLBACK)
		return fail(self, BAD_VALUE);
	if (kind == SQL_HANDLE_DBC)
		return ((connection *)self)->connected ? end_transaction((connection *)self, how) : fail(self, NOT_CONNECTED);
	if (kind != SQL_HANDLE_ENV)
		return fail(self, BAD_TYPE);
	/* All the connections of the environment; the worst answer is the one that counts. */
	for (line = ((environment *)self)->connections; line; line = line->next)
		if (line->connected && !SQL_SUCCEEDED(end_transaction(line, how)))
			result = SQL_ERROR;
	return leave(self, result);
}

SQLRETURN SQL_API SQLTransact(SQLHENV env, SQLHDBC given, SQLUSMALLINT how)
{
	return given ? SQLEndTran(SQL_HANDLE_DBC, given, (SQLSMALLINT)how) : SQLEndTran(SQL_HANDLE_ENV, env, (SQLSMALLINT)how);
}
