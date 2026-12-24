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
