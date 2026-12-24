/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven odbc32 component: attributes of environments, connections and statements, and the options that ODBC 2 had for them. */
#include "manager.h"

static SQLUINTEGER pooling = SQL_CP_OFF;

SQLRETURN SQL_API SQLSetEnvAttr(SQLHENV given, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER length)
{
	const SQLUINTEGER number = (SQLUINTEGER)(ULONG_PTR)value;
	environment *const self = enter(given, SQL_HANDLE_ENV);
	(void)length;
	/* Pooling is for the whole program. Connections end when the program ends them, with it or without. */
	if (attribute == SQL_ATTR_CONNECTION_POOLING && (self || !given)) {
		if (number > SQL_CP_ONE_PER_HENV && number != 3)
			return self ? fail(&self->base, BAD_VALUE) : SQL_ERROR;
		pooling = number;
		return self ? leave(&self->base, SQL_SUCCESS) : SQL_SUCCESS;
	}
	if (!self)
		return SQL_INVALID_HANDLE;
	switch (attribute) {
	case SQL_ATTR_ODBC_VERSION:
		if (self->connections)
			return fail(&self->base, SEQUENCE);
		if (number != SQL_OV_ODBC2 && number != SQL_OV_ODBC3 && number != SQL_OV_ODBC3_80)
			return fail(&self->base, BAD_VALUE);
		self->version = number;
		break;
	case SQL_ATTR_CP_MATCH:
		if (number > SQL_CP_RELAXED_MATCH)
			return fail(&self->base, BAD_VALUE);
		self->match = number;
		break;
	case SQL_ATTR_OUTPUT_NTS:
		if (number != SQL_TRUE)
			return fail(&self->base, number ? BAD_VALUE : NOT_IMPLEMENTED);
		break;
	default:
		return fail(&self->base, BAD_OPTION);
	}
	return leave(&self->base, SQL_SUCCESS);
}

SQLRETURN SQL_API SQLGetEnvAttr(SQLHENV given, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER room, SQLINTEGER *length)
{
	environment *const self = enter(given, SQL_HANDLE_ENV);
	SQLUINTEGER number;
	(void)room;
	if (!self && (given || attribute != SQL_ATTR_CONNECTION_POOLING))
		return SQL_INVALID_HANDLE;
	switch (attribute) {
	case SQL_ATTR_CONNECTION_POOLING: number = pooling; break;
	case SQL_ATTR_ODBC_VERSION: number = self->version; break;
	case SQL_ATTR_CP_MATCH: number = self->match; break;
	case SQL_ATTR_OUTPUT_NTS: number = SQL_TRUE; break;
	default: return fail(&self->base, BAD_OPTION);
	}
	if (value)
		*(SQLUINTEGER *)value = number;
	if (length)
		*length = sizeof number;
	return self ? leave(&self->base, SQL_SUCCESS) : SQL_SUCCESS;
}

/* ---- connections ---- */

static BOOL is_text(SQLINTEGER attribute)
{
	return attribute == SQL_ATTR_CURRENT_CATALOG || attribute == SQL_ATTR_TRACEFILE || attribute == SQL_ATTR_TRANSLATE_LIB;
}

/* The lengths of texts count bytes in both widths. */
static SQLRETURN set_real(connection *self, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER length, BOOL wide)
{
	driver *const what = self->base.driver;
	const BOOL modern = HAS_WIDE(what, SQLSetConnectAttr) || HAS(what, SQLSetConnectAttr);
	const BOOL driver_wide = modern ? HAS_WIDE(what, SQLSetConnectAttr) : HAS_WIDE(what, SQLSetConnectOption);
	SQLRETURN result = SQL_ERROR;
	passed text = {value, length, NULL};
	if (!modern && !driver_wide && !HAS(what, SQLSetConnectOption))
		return fail(&self->base, NO_FUNCTION);
	if (is_text(attribute)) {
		if (!pass_text(&text, value, length == SQL_NTS ? SQL_NTS : length / (wide ? (int)sizeof(WCHAR) : 1), wide, driver_wide))
			return fail(&self->base, NO_MEMORY);
		if (driver_wide && text.length != SQL_NTS)
			text.length *= sizeof(WCHAR);
	}
	if (modern)
		result = driver_wide ? CALL_WIDE(what, SQLSetConnectAttr)(self->base.real, attribute, text.text, text.length) :
			CALL(what, SQLSetConnectAttr)(self->base.real, attribute, text.text, text.length);
	else
		result = driver_wide ? CALL_WIDE(what, SQLSetConnectOption)(self->base.real, (SQLUSMALLINT)attribute, (SQLULEN)text.text) :
			CALL(what, SQLSetConnectOption)(self->base.real, (SQLUSMALLINT)attribute, (SQLULEN)text.text);
	drop_text(&text);
	return result;
}

static void drop_one(saved *one)
{
	free_memory(one->text);
	free_memory(one);
}

void drop_saved(connection *self)
{
	saved *one;
	while ((one = self->attributes)) {
		self->attributes = one->next;
		drop_one(one);
	}
}

static SQLRETURN save(connection *self, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER length, BOOL wide)
{
	saved **link, *const one = take_memory(sizeof *one);
	if (!one)
		return fail(&self->base, NO_MEMORY);
	one->attribute = attribute;
	one->value = value;
	one->length = length;
	if (is_text(attribute)) {
		one->text = widen(value, length == SQL_NTS ? SQL_NTS : length / (wide ? (int)sizeof(WCHAR) : 1), wide);
		one->value = one->text;
		one->length = SQL_NTS;
	}
	/* The last value of an attribute counts, and drivers get them in the order in which they were set. */
	for (link = &self->attributes; *link;) {
		saved *const old = *link;
		if (old->attribute == attribute) {
			*link = old->next;
			drop_one(old);
		} else {
			link = &old->next;
		}
	}
	*link = one;
	return leave(&self->base, SQL_SUCCESS);
}

void apply_saved(connection *self)
{
	const saved *one;
	for (one = self->attributes; one; one = one->next)
		if (!SQL_SUCCEEDED(set_real(self, one->attribute, one->value, one->length, TRUE)))
			warn(&self->base, NO_SET);
}

static SQLRETURN set_connect(connection *self, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER length, BOOL wide)
{
	const SQLUINTEGER number = (SQLUINTEGER)(ULONG_PTR)value;
	switch (attribute) {
	/* The manager's own. */
	case SQL_ATTR_ODBC_CURSORS:
		if (self->connected)
			return fail(&self->base, CONNECTED);
		if (number > SQL_CUR_USE_DRIVER)
			return fail(&self->base, BAD_VALUE);
		self->cursors = number;
		return leave(&self->base, SQL_SUCCESS);
	case SQL_ATTR_TRACE:
		if (number > SQL_OPT_TRACE_ON)
			return fail(&self->base, BAD_VALUE);
		self->trace = number;
		return leave(&self->base, SQL_SUCCESS);
	case SQL_ATTR_TRACEFILE:
		free_memory(self->trace_file);
		self->trace_file = widen(value, length == SQL_NTS ? SQL_NTS : length / (wide ? (int)sizeof(WCHAR) : 1), wide);
		return leave(&self->base, SQL_SUCCESS);
	case SQL_ATTR_CONNECTION_DEAD: case SQL_ATTR_AUTO_IPD:
		return fail(&self->base, BAD_OPTION);
	}
	if (!self->connected)
		return save(self, attribute, value, length, wide);
	return leave(&self->base, set_real(self, attribute, value, length, wide));
}

SQLRETURN SQL_API SQLSetConnectAttr(SQLHDBC given, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER length)
{
	connection *const self = enter_line(given);
	return self ? set_connect(self, attribute, value, length, FALSE) : SQL_INVALID_HANDLE;
}

SQLRETURN SQL_API SQLSetConnectAttrW(SQLHDBC given, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER length)
{
	connection *const self = enter_line(given);
	return self ? set_connect(self, attribute, value, length, TRUE) : SQL_INVALID_HANDLE;
}

SQLRETURN SQL_API SQLSetConnectOption(SQLHDBC given, SQLUSMALLINT option, SQLULEN value)
{
	connection *const self = enter_line(given);
	return self ? set_connect(self, option, (SQLPOINTER)value, is_text(option) ? SQL_NTS : 0, FALSE) : SQL_INVALID_HANDLE;
}

SQLRETURN SQL_API SQLSetConnectOptionW(SQLHDBC given, SQLUSMALLINT option, SQLULEN value)
{
	connection *const self = enter_line(given);
	return self ? set_connect(self, option, (SQLPOINTER)value, is_text(option) ? SQL_NTS : 0, TRUE) : SQL_INVALID_HANDLE;
}

static SQLRETURN give_number(connection *self, SQLPOINTER out, SQLINTEGER *length, SQLUINTEGER number)
{
	if (out)
		*(SQLUINTEGER *)out = number;
	if (length)
		*length = sizeof number;
	return leave(&self->base, SQL_SUCCESS);
}

static SQLRETURN give_own_text(connection *self, const WCHAR *text, SQLPOINTER out, SQLINTEGER room, SQLINTEGER *length, BOOL wide)
{
	const int unit = wide ? sizeof(WCHAR) : 1;
	BOOL whole;
	const SQLINTEGER size = put_text(text ? text : L"", out, room / unit, wide, &whole);
	if (length)
		*length = size * unit;
	return whole ? leave(&self->base, SQL_SUCCESS) : warn(&self->base, CUT_TEXT);
}

static SQLRETURN get_connect(connection *self, SQLINTEGER attribute, SQLPOINTER out, SQLINTEGER room, SQLINTEGER *length, BOOL wide)
{
	driver *const what = self->base.driver;
	const int unit = wide ? sizeof(WCHAR) : 1;
	BOOL modern, driver_wide, whole;
	SQLINTEGER written = 0;
	awaited back = {out, room, NULL};
	SQLRETURN result;
	switch (attribute) {
	case SQL_ATTR_ODBC_CURSORS: return give_number(self, out, length, self->cursors);
	case SQL_ATTR_TRACE: return give_number(self, out, length, self->trace);
	case SQL_ATTR_TRACEFILE: return give_own_text(self, self->trace_file, out, room, length, wide);
	}
	if (!self->connected) {
		const saved *one;
		for (one = self->attributes; one; one = one->next)
			if (one->attribute == attribute)
				return one->text ? give_own_text(self, one->text, out, room, length, wide) : give_number(self, out, length, (SQLUINTEGER)(ULONG_PTR)one->value);
		if (attribute == SQL_ATTR_AUTOCOMMIT)
			return give_number(self, out, length, SQL_AUTOCOMMIT_ON);
		if (attribute == SQL_ATTR_ACCESS_MODE)
			return give_number(self, out, length, SQL_MODE_READ_WRITE);
		return fail(&self->base, NOT_CONNECTED);
	}
	modern = HAS_WIDE(what, SQLGetConnectAttr) || HAS(what, SQLGetConnectAttr);
	driver_wide = modern ? HAS_WIDE(what, SQLGetConnectAttr) : HAS_WIDE(what, SQLGetConnectOption);
	if (!modern && !driver_wide && !HAS(what, SQLGetConnectOption))
		return fail(&self->base, NO_FUNCTION);
	if (is_text(attribute)) {
		if (!await_text(&back, out, room / unit, wide, driver_wide))
			return fail(&self->base, NO_MEMORY);
		back.room *= driver_wide ? sizeof(WCHAR) : 1;
	}
	if (modern)
		result = driver_wide ? CALL_WIDE(what, SQLGetConnectAttr)(self->base.real, attribute, back.at, back.room, &written) :
			CALL(what, SQLGetConnectAttr)(self->base.real, attribute, back.at, back.room, &written);
	else
		result = driver_wide ? CALL_WIDE(what, SQLGetConnectOption)(self->base.real, (SQLUSMALLINT)attribute, back.at) :
			CALL(what, SQLGetConnectOption)(self->base.real, (SQLUSMALLINT)attribute, back.at);
	if (!is_text(attribute) || !SQL_SUCCEEDED(result)) {
		free_memory(back.made);
		if (length)
			*length = modern ? written : (SQLINTEGER)sizeof(SQLUINTEGER);
		return leave(&self->base, result);
	}
	if (!modern && back.at)
		written = driver_wide ? lstrlenW(back.at) * (int)sizeof(WCHAR) : lstrlenA(back.at);
	written = give_text(&back, out, room / unit, driver_wide ? written / (int)sizeof(WCHAR) : written, wide, &whole);
	if (length)
		*length = written * unit;
	return whole || result != SQL_SUCCESS ? leave(&self->base, result) : warn(&self->base, CUT_TEXT);
}

SQLRETURN SQL_API SQLGetConnectAttr(SQLHDBC given, SQLINTEGER attribute, SQLPOINTER out, SQLINTEGER room, SQLINTEGER *length)
{
	connection *const self = enter_line(given);
	return self ? get_connect(self, attribute, out, room, length, FALSE) : SQL_INVALID_HANDLE;
}

SQLRETURN SQL_API SQLGetConnectAttrW(SQLHDBC given, SQLINTEGER attribute, SQLPOINTER out, SQLINTEGER room, SQLINTEGER *length)
{
	connection *const self = enter_line(given);
	return self ? get_connect(self, attribute, out, room, length, TRUE) : SQL_INVALID_HANDLE;
}

SQLRETURN SQL_API SQLGetConnectOption(SQLHDBC given, SQLUSMALLINT option, SQLPOINTER out)
{
	return SQLGetConnectAttr(given, option, out, SQL_MAX_OPTION_STRING_LENGTH, NULL);
}

SQLRETURN SQL_API SQLGetConnectOptionW(SQLHDBC given, SQLUSMALLINT option, SQLPOINTER out)
{
	return SQLGetConnectAttrW(given, option, out, SQL_MAX_OPTION_STRING_LENGTH * sizeof(WCHAR), NULL);
}

/* ---- statements ---- */

static BOOL is_modern(const driver *what) { return HAS_WIDE(what, SQLSetStmtAttr) || HAS(what, SQLSetStmtAttr); }

static SQLRETURN set_statement(SQLHSTMT given, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER length)
{
	statement *const self = enter_statement(given);
	driver *what;
	if (!self)
		return SQL_INVALID_HANDLE;
	what = self->base.driver;
	if (self->progress == NEEDS_DATA)
		return fail(&self->base, SEQUENCE);
	if (attribute == SQL_ATTR_IMP_ROW_DESC || attribute == SQL_ATTR_IMP_PARAM_DESC)
		return fail(&self->base, BAD_ATTRIBUTE);
	if ((attribute == SQL_ATTR_APP_ROW_DESC || attribute == SQL_ATTR_APP_PARAM_DESC) && value) {
		const descriptor *const one = enter_descriptor(value);
		if (!one || one->line != self->line)
			return fail(&self->base, BAD_VALUE);
		value = one->base.real;
	}
	if (is_modern(what))
		return leave(&self->base, HAS_WIDE(what, SQLSetStmtAttr) ? CALL_WIDE(what, SQLSetStmtAttr)(self->base.real, attribute, value, length) :
			CALL(what, SQLSetStmtAttr)(self->base.real, attribute, value, length));
	switch (attribute) {
	case SQL_ATTR_ROWS_FETCHED_PTR: self->fetched = value; return leave(&self->base, SQL_SUCCESS);
	case SQL_ATTR_ROW_STATUS_PTR: self->states = value; return leave(&self->base, SQL_SUCCESS);
	case SQL_ATTR_ROW_ARRAY_SIZE: attribute = SQL_ROWSET_SIZE; break;
	}
	if (attribute == SQL_ROWSET_SIZE)
		self->rowset = (SQLULEN)value;
	if (attribute > SQL_USE_BOOKMARKS && attribute < 1000)
		return fail(&self->base, NOT_IMPLEMENTED);
	if (!HAS(what, SQLSetStmtOption))
		return fail(&self->base, NO_FUNCTION);
	return leave(&self->base, CALL(what, SQLSetStmtOption)(self->base.real, (SQLUSMALLINT)attribute, (SQLULEN)value));
}

SQLRETURN SQL_API SQLSetStmtAttr(SQLHSTMT given, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER length)
{
	return set_statement(given, attribute, value, length);
}

SQLRETURN SQL_API SQLSetStmtAttrW(SQLHSTMT given, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER length)
{
	return set_statement(given, attribute, value, length);
}

SQLRETURN SQL_API SQLSetStmtOption(SQLHSTMT given, SQLUSMALLINT option, SQLULEN value) { return set_statement(given, option, (SQLPOINTER)value, 0); }

static SQLRETURN get_statement(SQLHSTMT given, SQLINTEGER attribute, SQLPOINTER out, SQLINTEGER room, SQLINTEGER *length)
{
	statement *const self = enter_statement(given);
	SQLRETURN result;
	driver *what;
	if (!self)
		return SQL_INVALID_HANDLE;
	what = self->base.driver;
	if (!is_modern(what)) {
		switch (attribute) {
		case SQL_ATTR_ROWS_FETCHED_PTR: *(SQLULEN **)out = self->fetched; return leave(&self->base, SQL_SUCCESS);
		case SQL_ATTR_ROW_STATUS_PTR: *(SQLUSMALLINT **)out = self->states; return leave(&self->base, SQL_SUCCESS);
		case SQL_ATTR_ROW_ARRAY_SIZE: attribute = SQL_ROWSET_SIZE; break;
		}
		if (attribute > SQL_ROW_NUMBER && attribute < 1000)
			return fail(&self->base, NOT_IMPLEMENTED);
		if (!HAS(what, SQLGetStmtOption))
			return fail(&self->base, NO_FUNCTION);
		if (length)
			*length = sizeof(SQLULEN);
		return leave(&self->base, CALL(what, SQLGetStmtOption)(self->base.real, (SQLUSMALLINT)attribute, out));
	}
	if (!HAS_WIDE(what, SQLGetStmtAttr) && !HAS(what, SQLGetStmtAttr))
		return fail(&self->base, NO_FUNCTION);
	result = HAS_WIDE(what, SQLGetStmtAttr) ? CALL_WIDE(what, SQLGetStmtAttr)(self->base.real, attribute, out, room, length) :
		CALL(what, SQLGetStmtAttr)(self->base.real, attribute, out, room, length);
	if (attribute >= SQL_ATTR_APP_ROW_DESC && attribute <= SQL_ATTR_IMP_PARAM_DESC && SQL_SUCCEEDED(result) && out) {
		descriptor *const one = part_of(self, attribute - SQL_ATTR_APP_ROW_DESC, *(SQLHANDLE *)out);
		if (!one)
			return fail(&self->base, NO_MEMORY);
		*(SQLHANDLE *)out = one;
	}
	return leave(&self->base, result);
}

SQLRETURN SQL_API SQLGetStmtAttr(SQLHSTMT given, SQLINTEGER attribute, SQLPOINTER out, SQLINTEGER room, SQLINTEGER *length)
{
	return get_statement(given, attribute, out, room, length);
}

SQLRETURN SQL_API SQLGetStmtAttrW(SQLHSTMT given, SQLINTEGER attribute, SQLPOINTER out, SQLINTEGER room, SQLINTEGER *length)
{
	return get_statement(given, attribute, out, room, length);
}

SQLRETURN SQL_API SQLGetStmtOption(SQLHSTMT given, SQLUSMALLINT option, SQLPOINTER out) { return get_statement(given, option, out, SQL_MAX_OPTION_STRING_LENGTH, NULL); }

/* Three things at once that ODBC 3 sets one by one. */
SQLRETURN SQL_API SQLSetScrollOptions(SQLHSTMT given, SQLUSMALLINT concurrency, SQLLEN keyset, SQLUSMALLINT rowset)
{
	statement *const self = enter_statement(given);
	SQLULEN type;
	SQLRETURN result;
	if (!self)
		return SQL_INVALID_HANDLE;
	if (HAS(self->base.driver, SQLSetScrollOptions))
		return leave(&self->base, CALL(self->base.driver, SQLSetScrollOptions)(self->base.real, concurrency, keyset, rowset));
	switch (keyset) {
	case SQL_SCROLL_FORWARD_ONLY: type = SQL_CURSOR_FORWARD_ONLY; break;
	case SQL_SCROLL_KEYSET_DRIVEN: type = SQL_CURSOR_KEYSET_DRIVEN; break;
	case SQL_SCROLL_DYNAMIC: type = SQL_CURSOR_DYNAMIC; break;
	case SQL_SCROLL_STATIC: type = SQL_CURSOR_STATIC; break;
	default:
		if (keyset < (SQLLEN)rowset)
			return fail(&self->base, BAD_VALUE);
		type = SQL_CURSOR_KEYSET_DRIVEN;
		break;
	}
	if (!SQL_SUCCEEDED(result = set_statement(given, SQL_ATTR_CURSOR_TYPE, (SQLPOINTER)type, 0)) ||
		!SQL_SUCCEEDED(result = set_statement(given, SQL_ATTR_CONCURRENCY, (SQLPOINTER)(ULONG_PTR)concurrency, 0)))
		return result;
	if (keyset > 0 && !SQL_SUCCEEDED(result = set_statement(given, SQL_ATTR_KEYSET_SIZE, (SQLPOINTER)keyset, 0)))
		return result;
	return set_statement(given, SQL_ROWSET_SIZE, (SQLPOINTER)(ULONG_PTR)rowset, 0);
}

SQLRETURN SQL_API SQLParamOptions(SQLHSTMT given, SQLULEN count, SQLULEN *at)
{
	statement *const self = enter_statement(given);
	SQLRETURN result;
	if (!self)
		return SQL_INVALID_HANDLE;
	if (HAS(self->base.driver, SQLParamOptions))
		return leave(&self->base, CALL(self->base.driver, SQLParamOptions)(self->base.real, count, at));
	result = set_statement(given, SQL_ATTR_PARAMSET_SIZE, (SQLPOINTER)count, 0);
	return SQL_SUCCEEDED(result) ? set_statement(given, SQL_ATTR_PARAMS_PROCESSED_PTR, at, 0) : result;
}
