/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven odbc32 component: what a driver and its data source can do. */
#include "manager.h"

static BOOL is_text(SQLUSMALLINT what)
{
	switch (what) {
	case SQL_DATA_SOURCE_NAME: case SQL_DRIVER_NAME: case SQL_DRIVER_VER: case SQL_ODBC_VER: case SQL_ROW_UPDATES: case SQL_SERVER_NAME:
	case SQL_SEARCH_PATTERN_ESCAPE: case SQL_DATABASE_NAME: case SQL_DBMS_NAME: case SQL_DBMS_VER: case SQL_ACCESSIBLE_TABLES:
	case SQL_ACCESSIBLE_PROCEDURES: case SQL_PROCEDURES: case SQL_DATA_SOURCE_READ_ONLY: case SQL_EXPRESSIONS_IN_ORDERBY: case SQL_IDENTIFIER_QUOTE_CHAR:
	case SQL_MULT_RESULT_SETS: case SQL_MULTIPLE_ACTIVE_TXN: case SQL_OUTER_JOINS: case SQL_OWNER_TERM: case SQL_PROCEDURE_TERM:
	case SQL_QUALIFIER_NAME_SEPARATOR: case SQL_QUALIFIER_TERM: case SQL_TABLE_TERM: case SQL_USER_NAME: case SQL_ODBC_SQL_OPT_IEF:
	case SQL_DRIVER_ODBC_VER: case SQL_COLUMN_ALIAS: case SQL_KEYWORDS: case SQL_ORDER_BY_COLUMNS_IN_SELECT: case SQL_SPECIAL_CHARACTERS:
	case SQL_MAX_ROW_SIZE_INCLUDES_LONG: case SQL_LIKE_ESCAPE_CLAUSE: case SQL_NEED_LONG_DATA_LEN: case SQL_DM_VER: case SQL_XOPEN_CLI_YEAR:
	case SQL_DESCRIBE_PARAMETER: case SQL_CATALOG_NAME: case SQL_COLLATION_SEQ:
		return TRUE;
	}
	return FALSE;
}

static SQLRETURN give_own(connection *self, const WCHAR *text, void *out, SQLSMALLINT room, SQLSMALLINT *length, BOOL wide)
{
	const int unit = wide ? sizeof(WCHAR) : 1;
	BOOL whole;
	const SQLINTEGER size = put_text(text, out, room / unit, wide, &whole);
	if (length)
		*length = (SQLSMALLINT)(size * unit);
	return whole ? leave(&self->base, SQL_SUCCESS) : warn(&self->base, CUT_TEXT);
}

static SQLRETURN give_handle(connection *self, SQLHANDLE real, void *out, SQLSMALLINT *length)
{
	if (out)
		*(SQLHANDLE *)out = real;
	if (length)
		*length = sizeof real;
	return leave(&self->base, SQL_SUCCESS);
}

/* The lengths count bytes in both widths. */
static SQLRETURN get_info(SQLHDBC given, SQLUSMALLINT asked, void *out, SQLSMALLINT room, SQLSMALLINT *length, BOOL wide)
{
	connection *const self = enter_line(given);
	const int unit = wide ? sizeof(WCHAR) : 1;
	SQLSMALLINT written = 0;
	BOOL driver_wide, whole;
	SQLINTEGER size;
	SQLRETURN result;
	awaited back = {out, room, NULL};
	handle *inner;
	if (!self)
		return SQL_INVALID_HANDLE;
	if (room < 0 && is_text(asked))
		return fail(&self->base, BAD_LENGTH);
	/* What the manager knows itself, the version even without a connection. */
	switch (asked) {
	case SQL_ODBC_VER: return give_own(self, L"03.80", out, room, length, wide);
	case SQL_DM_VER: return give_own(self, L"03.80.0000.0000", out, room, length, wide);
	}
	if (!self->connected)
		return fail(&self->base, NOT_CONNECTED);
	switch (asked) {
	case SQL_DRIVER_HENV: return give_handle(self, self->service->real, out, length);
	case SQL_DRIVER_HDBC: return give_handle(self, self->base.real, out, length);
	case SQL_DRIVER_HLIB: return give_handle(self, self->base.driver->library, out, length);
	/* The program puts its own handle where the driver's comes back. */
	case SQL_DRIVER_HSTMT: case SQL_DRIVER_HDESC:
		inner = out ? *(SQLHANDLE *)out : NULL;
		if (!inner || inner->mark != HANDLE_MARK || inner->kind != (asked == SQL_DRIVER_HSTMT ? SQL_HANDLE_STMT : SQL_HANDLE_DESC))
			return fail(&self->base, BAD_VALUE);
		return give_handle(self, inner->real, out, length);
	}
	driver_wide = HAS_WIDE(self->base.driver, SQLGetInfo);
	if (!driver_wide && !HAS(self->base.driver, SQLGetInfo))
		return fail(&self->base, NO_FUNCTION);
	if (is_text(asked)) {
		if (!await_text(&back, out, room / unit, wide, driver_wide))
			return fail(&self->base, NO_MEMORY);
		back.room *= driver_wide ? sizeof(WCHAR) : 1;
		back.room = min(back.room, 0x7ffe);
	}
	result = driver_wide ? CALL_WIDE(self->base.driver, SQLGetInfo)(self->base.real, asked, back.at, (SQLSMALLINT)back.room, &written) :
		CALL(self->base.driver, SQLGetInfo)(self->base.real, asked, back.at, (SQLSMALLINT)back.room, &written);
	if (!SQL_SUCCEEDED(result) || !is_text(asked)) {
		free_memory(back.made);
		if (length)
			*length = written;
		return leave(&self->base, result);
	}
	size = give_text(&back, out, room / unit, driver_wide ? written / (int)sizeof(WCHAR) : written, wide, &whole);
	if (length)
		*length = (SQLSMALLINT)(size * unit);
	return whole || result != SQL_SUCCESS ? leave(&self->base, result) : warn(&self->base, CUT_TEXT);
}

SQLRETURN SQL_API SQLGetInfo(SQLHDBC given, SQLUSMALLINT asked, SQLPOINTER out, SQLSMALLINT room, SQLSMALLINT *length)
{
	return get_info(given, asked, out, room, length, FALSE);
}

SQLRETURN SQL_API SQLGetInfoW(SQLHDBC given, SQLUSMALLINT asked, SQLPOINTER out, SQLSMALLINT room, SQLSMALLINT *length)
{
	return get_info(given, asked, out, room, length, TRUE);
}

#define NUMBER(name, id) id,
static const SQLUSMALLINT numbers[FUNCTIONS] = {PLAIN_FUNCTIONS(NUMBER) TEXT_FUNCTIONS(NUMBER)};
#undef NUMBER

/* The functions that the manager answers without the driver, or out of others that it has. */
static BOOL is_own(const driver *what, SQLUSMALLINT number)
{
	switch (number) {
	case SQL_API_SQLALLOCHANDLE: case SQL_API_SQLFREEHANDLE: case SQL_API_SQLALLOCENV: case SQL_API_SQLALLOCCONNECT: case SQL_API_SQLALLOCSTMT:
	case SQL_API_SQLFREEENV: case SQL_API_SQLFREECONNECT: case SQL_API_SQLDATASOURCES: case SQL_API_SQLDRIVERS: case SQL_API_SQLGETFUNCTIONS:
	case SQL_API_SQLGETENVATTR: case SQL_API_SQLSETENVATTR: case SQL_API_SQLGETDIAGREC: case SQL_API_SQLGETDIAGFIELD: case SQL_API_SQLERROR:
		return TRUE;
	case SQL_API_SQLENDTRAN: return HAS(what, SQLTransact);
	case SQL_API_SQLTRANSACT: return HAS(what, SQLEndTran);
	case SQL_API_SQLCLOSECURSOR: return HAS(what, SQLFreeStmt);
	case SQL_API_SQLFETCHSCROLL: return HAS(what, SQLExtendedFetch);
	case SQL_API_SQLBINDPARAM: case SQL_API_SQLSETPARAM: return HAS(what, SQLBindParameter);
	case SQL_API_SQLSETSCROLLOPTIONS: case SQL_API_SQLPARAMOPTIONS: return HAS(what, SQLSetStmtAttr) || HAS_WIDE(what, SQLSetStmtAttr);
	case SQL_API_SQLSETSTMTATTR: return HAS(what, SQLSetStmtOption);
	case SQL_API_SQLSETSTMTOPTION: return HAS(what, SQLSetStmtAttr) || HAS_WIDE(what, SQLSetStmtAttr);
	case SQL_API_SQLGETSTMTATTR: return HAS(what, SQLGetStmtOption);
	case SQL_API_SQLGETSTMTOPTION: return HAS(what, SQLGetStmtAttr) || HAS_WIDE(what, SQLGetStmtAttr);
	case SQL_API_SQLSETCONNECTATTR: return HAS(what, SQLSetConnectOption) || HAS_WIDE(what, SQLSetConnectOption);
	case SQL_API_SQLSETCONNECTOPTION: return HAS(what, SQLSetConnectAttr) || HAS_WIDE(what, SQLSetConnectAttr);
	case SQL_API_SQLGETCONNECTATTR: return HAS(what, SQLGetConnectOption) || HAS_WIDE(what, SQLGetConnectOption);
	case SQL_API_SQLGETCONNECTOPTION: return HAS(what, SQLGetConnectAttr) || HAS_WIDE(what, SQLGetConnectAttr);
	}
	return FALSE;
}

static BOOL has_function(const connection *self, SQLUSMALLINT number)
{
	driver *const what = self->base.driver;
	SQLUSMALLINT supported = SQL_FALSE;
	int index;
	if (is_own(what, number))
		return TRUE;
	for (index = 0; index < FUNCTIONS; ++index)
		if (numbers[index] == number && (what->narrow_one[index] || what->wide_one[index]))
			break;
	if (index == FUNCTIONS)
		return FALSE;
	/* A driver may have a function only to say that it cannot do it. */
	return !HAS(what, SQLGetFunctions) || !SQL_SUCCEEDED(CALL(what, SQLGetFunctions)(self->base.real, number, &supported)) || supported;
}

SQLRETURN SQL_API SQLGetFunctions(SQLHDBC given, SQLUSMALLINT asked, SQLUSMALLINT *supported)
{
	connection *const self = enter_line(given);
	int index;
	if (!self)
		return SQL_INVALID_HANDLE;
	if (!self->connected)
		return fail(&self->base, SEQUENCE);
	if (!supported)
		return fail(&self->base, BAD_NULL);
	if (asked == SQL_API_ALL_FUNCTIONS) {
		ZeroMemory(supported, 100 * sizeof *supported);
		for (index = 1; index < 100; ++index)
			supported[index] = has_function(self, (SQLUSMALLINT)index);
	} else if (asked == SQL_API_ODBC3_ALL_FUNCTIONS) {
		ZeroMemory(supported, SQL_API_ODBC3_ALL_FUNCTIONS_SIZE * sizeof *supported);
		for (index = 1; index < 2000; index = index == 99 ? 1001 : index + 1)
			if (has_function(self, (SQLUSMALLINT)index))
				supported[index >> 4] |= 1 << (index & 15);
	} else if (asked < 2000) {
		*supported = has_function(self, asked);
	} else {
		return fail(&self->base, BAD_INFORMATION);
	}
	return leave(&self->base, SQL_SUCCESS);
}

/* How long the manager waits for a connection of the pool, kept for the tools that set it. */
static DWORD try_wait = 120;

BOOL SQL_API ODBCSetTryWaitValue(DWORD value)
{
	try_wait = value;
	return TRUE;
}

DWORD SQL_API ODBCGetTryWaitValue(void) { return try_wait; }
