/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven odbc32 component: the columns of an answer, cursors, descriptors and what the driver makes of a statement. */
#include "manager.h"

/* The two lengths that a call with a text back may count in: characters, or bytes. */
static int units(BOOL wide) { return wide ? sizeof(WCHAR) : 1; }

static statement *enter_described(SQLHSTMT given, SQLRETURN *refused)
{
	statement *const self = enter_idle(given, refused);
	if (self && self->progress == ALLOCATED) {
		*refused = fail(&self->base, SEQUENCE);
		return NULL;
	}
	return self;
}

static SQLRETURN describe(SQLHSTMT given, SQLUSMALLINT column, void *name, SQLSMALLINT room, SQLSMALLINT *length, SQLSMALLINT *type, SQLULEN *size,
	SQLSMALLINT *digits, SQLSMALLINT *nullable, BOOL wide)
{
	SQLRETURN result;
	statement *const self = enter_described(given, &result);
	SQLSMALLINT written = 0;
	BOOL driver_wide, whole;
	SQLINTEGER count;
	awaited back;
	if (!self)
		return result;
	if (room < 0)
		return fail(&self->base, BAD_LENGTH);
	driver_wide = HAS_WIDE(self->base.driver, SQLDescribeCol);
	if (!driver_wide && !HAS(self->base.driver, SQLDescribeCol))
		return fail(&self->base, NO_FUNCTION);
	if (!await_text(&back, name, room, wide, driver_wide))
		return fail(&self->base, NO_MEMORY);
	if (driver_wide)
		result = CALL_WIDE(self->base.driver, SQLDescribeCol)(self->base.real, column, back.at, (SQLSMALLINT)back.room, &written, type, size, digits, nullable);
	else
		result = CALL(self->base.driver, SQLDescribeCol)(self->base.real, column, back.at, (SQLSMALLINT)back.room, &written, type, size, digits, nullable);
	if (!SQL_SUCCEEDED(result)) {
		free_memory(back.made);
		return leave(&self->base, result);
	}
	count = give_text(&back, name, room, written, wide, &whole);
	if (length)
		*length = (SQLSMALLINT)count;
	return whole || result != SQL_SUCCESS ? leave(&self->base, result) : warn(&self->base, CUT_TEXT);
}

SQLRETURN SQL_API SQLDescribeCol(SQLHSTMT given, SQLUSMALLINT column, SQLCHAR *name, SQLSMALLINT room, SQLSMALLINT *length, SQLSMALLINT *type, SQLULEN *size,
	SQLSMALLINT *digits, SQLSMALLINT *nullable)
{
	return describe(given, column, name, room, length, type, size, digits, nullable, FALSE);
}

SQLRETURN SQL_API SQLDescribeColW(SQLHSTMT given, SQLUSMALLINT column, SQLWCHAR *name, SQLSMALLINT room, SQLSMALLINT *length, SQLSMALLINT *type, SQLULEN *size,
	SQLSMALLINT *digits, SQLSMALLINT *nullable)
{
	return describe(given, column, name, room, length, type, size, digits, nullable, TRUE);
}

static BOOL is_text_field(SQLSMALLINT field)
{
	switch (field) {
	case SQL_COLUMN_NAME: case SQL_DESC_TYPE_NAME: case SQL_DESC_TABLE_NAME: case SQL_DESC_SCHEMA_NAME: case SQL_DESC_CATALOG_NAME: case SQL_DESC_LABEL:
	case SQL_DESC_BASE_COLUMN_NAME: case SQL_DESC_BASE_TABLE_NAME: case SQL_DESC_LITERAL_PREFIX: case SQL_DESC_LITERAL_SUFFIX: case SQL_DESC_LOCAL_TYPE_NAME:
	case SQL_DESC_NAME:
		return TRUE;
	}
	return FALSE;
}

/* The fields that the two versions of ODBC number otherwise. */
static const struct {
	SQLUSMALLINT old_field, field;
} fields[] = {
	{SQL_COLUMN_COUNT, SQL_DESC_COUNT}, {SQL_COLUMN_NAME, SQL_DESC_NAME}, {SQL_COLUMN_NULLABLE, SQL_DESC_NULLABLE}, {SQL_COLUMN_LENGTH, SQL_DESC_OCTET_LENGTH},
	{SQL_COLUMN_PRECISION, SQL_DESC_PRECISION}, {SQL_COLUMN_SCALE, SQL_DESC_SCALE},
};

static SQLRETURN tell_column(SQLHSTMT given, SQLUSMALLINT column, SQLUSMALLINT field, SQLPOINTER out, SQLSMALLINT room, SQLSMALLINT *length, SQLLEN *number,
	BOOL old, BOOL wide)
{
	SQLRETURN result;
	statement *const self = enter_described(given, &result);
	const int unit = units(wide);
	SQLSMALLINT written = 0;
	SQLLEN value = 0;
	BOOL driver_wide, driver_old, whole;
	SQLINTEGER count;
	awaited back = {out, room, NULL};
	driver *what;
	int index;
	if (!self)
		return result;
	what = self->base.driver;
	/* The driver's own version of the call when it has it, else the other version. */
	driver_old = old ? HAS(what, SQLColAttributes) || HAS_WIDE(what, SQLColAttributes) : !HAS(what, SQLColAttribute) && !HAS_WIDE(what, SQLColAttribute);
	driver_wide = driver_old ? HAS_WIDE(what, SQLColAttributes) : HAS_WIDE(what, SQLColAttribute);
	if (!driver_wide && !(driver_old ? HAS(what, SQLColAttributes) : HAS(what, SQLColAttribute)))
		return fail(&self->base, NO_FUNCTION);
	if (old != driver_old)
		for (index = 0; index < (int)ARRAYSIZE(fields) - (old ? 3 : 0); ++index)
			if (field == (old ? fields[index].old_field : fields[index].field)) {
				field = old ? fields[index].field : fields[index].old_field;
				break;
			}
	if (is_text_field(field)) {
		if (room < 0)
			return fail(&self->base, BAD_LENGTH);
		if (!await_text(&back, out, room / unit, wide, driver_wide))
			return fail(&self->base, NO_MEMORY);
		back.room *= units(driver_wide);
	}
	if (driver_old)
		result = driver_wide ? CALL_WIDE(what, SQLColAttributes)(self->base.real, column, field, back.at, (SQLSMALLINT)back.room, &written, &value) :
			CALL(what, SQLColAttributes)(self->base.real, column, field, back.at, (SQLSMALLINT)back.room, &written, &value);
	else
		result = driver_wide ? CALL_WIDE(what, SQLColAttribute)(self->base.real, column, field, back.at, (SQLSMALLINT)back.room, &written, (void *)&value) :
			CALL(what, SQLColAttribute)(self->base.real, column, field, back.at, (SQLSMALLINT)back.room, &written, (void *)&value);
	if (!SQL_SUCCEEDED(result) || !is_text_field(field)) {
		free_memory(back.made);
		if (SQL_SUCCEEDED(result) && number)
			*number = value;
		if (length)
			*length = written;
		return leave(&self->base, result);
	}
	count = give_text(&back, out, room / unit, written / units(driver_wide), wide, &whole);
	if (length)
		*length = (SQLSMALLINT)(count * unit);
	return whole || result != SQL_SUCCESS ? leave(&self->base, result) : warn(&self->base, CUT_TEXT);
}

/* The headers give the number another type for each width of pointers; it is a SQLLEN in both. */
#ifdef _WIN64
typedef SQLLEN *column_number;
#else
typedef SQLPOINTER column_number;
#endif

SQLRETURN SQL_API SQLColAttribute(SQLHSTMT given, SQLUSMALLINT column, SQLUSMALLINT field, SQLPOINTER out, SQLSMALLINT room, SQLSMALLINT *length, column_number number)
{
	return tell_column(given, column, field, out, room, length, number, FALSE, FALSE);
}

SQLRETURN SQL_API SQLColAttributeW(SQLHSTMT given, SQLUSMALLINT column, SQLUSMALLINT field, SQLPOINTER out, SQLSMALLINT room, SQLSMALLINT *length, column_number number)
{
	return tell_column(given, column, field, out, room, length, number, FALSE, TRUE);
}

SQLRETURN SQL_API SQLColAttributes(SQLHSTMT given, SQLUSMALLINT column, SQLUSMALLINT field, SQLPOINTER out, SQLSMALLINT room, SQLSMALLINT *length, SQLLEN *number)
{
	return tell_column(given, column, field, out, room, length, number, TRUE, FALSE);
}

SQLRETURN SQL_API SQLColAttributesW(SQLHSTMT given, SQLUSMALLINT column, SQLUSMALLINT field, SQLPOINTER out, SQLSMALLINT room, SQLSMALLINT *length, SQLLEN *number)
{
	return tell_column(given, column, field, out, room, length, number, TRUE, TRUE);
}

/* ---- cursors ---- */

static SQLRETURN get_cursor(SQLHSTMT given, void *name, SQLSMALLINT room, SQLSMALLINT *length, BOOL wide)
{
	SQLRETURN result;
	statement *const self = enter_idle(given, &result);
	SQLSMALLINT written = 0;
	BOOL driver_wide, whole;
	SQLINTEGER count;
	awaited back;
	if (!self)
		return result;
	if (room < 0)
		return fail(&self->base, BAD_LENGTH);
	driver_wide = HAS_WIDE(self->base.driver, SQLGetCursorName);
	if (!driver_wide && !HAS(self->base.driver, SQLGetCursorName))
		return fail(&self->base, NO_FUNCTION);
	if (!await_text(&back, name, room, wide, driver_wide))
		return fail(&self->base, NO_MEMORY);
	result = driver_wide ? CALL_WIDE(self->base.driver, SQLGetCursorName)(self->base.real, back.at, (SQLSMALLINT)back.room, &written) :
		CALL(self->base.driver, SQLGetCursorName)(self->base.real, back.at, (SQLSMALLINT)back.room, &written);
	if (!SQL_SUCCEEDED(result)) {
		free_memory(back.made);
		return leave(&self->base, result);
	}
	count = give_text(&back, name, room, written, wide, &whole);
	if (length)
		*length = (SQLSMALLINT)count;
	return whole || result != SQL_SUCCESS ? leave(&self->base, result) : warn(&self->base, CUT_TEXT);
}

SQLRETURN SQL_API SQLGetCursorName(SQLHSTMT given, SQLCHAR *name, SQLSMALLINT room, SQLSMALLINT *length) { return get_cursor(given, name, room, length, FALSE); }
SQLRETURN SQL_API SQLGetCursorNameW(SQLHSTMT given, SQLWCHAR *name, SQLSMALLINT room, SQLSMALLINT *length) { return get_cursor(given, name, room, length, TRUE); }

static SQLRETURN set_cursor(SQLHSTMT given, const void *name, SQLSMALLINT length, BOOL wide)
{
	SQLRETURN result;
	statement *const self = enter_idle(given, &result);
	BOOL driver_wide;
	passed text;
	if (!self)
		return result;
	if (!name)
		return fail(&self->base, BAD_NULL);
	if (length < 0 && length != SQL_NTS)
		return fail(&self->base, BAD_LENGTH);
	if (self->progress >= EXECUTED)
		return fail(&self->base, BAD_CURSOR_STATE);
	driver_wide = HAS_WIDE(self->base.driver, SQLSetCursorName);
	if (!driver_wide && !HAS(self->base.driver, SQLSetCursorName))
		return fail(&self->base, NO_FUNCTION);
	if (!pass_text(&text, name, length, wide, driver_wide))
		return fail(&self->base, NO_MEMORY);
	result = driver_wide ? CALL_WIDE(self->base.driver, SQLSetCursorName)(self->base.real, text.text, (SQLSMALLINT)text.length) :
		CALL(self->base.driver, SQLSetCursorName)(self->base.real, text.text, (SQLSMALLINT)text.length);
	drop_text(&text);
	return leave(&self->base, result);
}

SQLRETURN SQL_API SQLSetCursorName(SQLHSTMT given, SQLCHAR *name, SQLSMALLINT length) { return set_cursor(given, name, length, FALSE); }
SQLRETURN SQL_API SQLSetCursorNameW(SQLHSTMT given, SQLWCHAR *name, SQLSMALLINT length) { return set_cursor(given, name, length, TRUE); }

/* ---- descriptors ---- */

static SQLRETURN set_field(SQLHDESC given, SQLSMALLINT number, SQLSMALLINT field, SQLPOINTER value, SQLINTEGER length, BOOL wide)
{
	descriptor *const self = enter_descriptor(given);
	BOOL driver_wide;
	SQLRETURN result;
	passed text = {value, length, NULL};
	if (!self)
		return SQL_INVALID_HANDLE;
	driver_wide = HAS_WIDE(self->base.driver, SQLSetDescField);
	if (!driver_wide && !HAS(self->base.driver, SQLSetDescField))
		return fail(&self->base, NO_FUNCTION);
	if (field != SQL_COLUMN_NAME && is_text_field(field)) {
		if (!pass_text(&text, value, length == SQL_NTS ? SQL_NTS : length / units(wide), wide, driver_wide))
			return fail(&self->base, NO_MEMORY);
		if (text.length != SQL_NTS)
			text.length *= units(driver_wide);
	}
	result = driver_wide ? CALL_WIDE(self->base.driver, SQLSetDescField)(self->base.real, number, field, text.text, text.length) :
		CALL(self->base.driver, SQLSetDescField)(self->base.real, number, field, text.text, text.length);
	drop_text(&text);
	return leave(&self->base, result);
}

SQLRETURN SQL_API SQLSetDescField(SQLHDESC given, SQLSMALLINT number, SQLSMALLINT field, SQLPOINTER value, SQLINTEGER length)
{
	return set_field(given, number, field, value, length, FALSE);
}

SQLRETURN SQL_API SQLSetDescFieldW(SQLHDESC given, SQLSMALLINT number, SQLSMALLINT field, SQLPOINTER value, SQLINTEGER length)
{
	return set_field(given, number, field, value, length, TRUE);
}

static SQLRETURN get_field(SQLHDESC given, SQLSMALLINT number, SQLSMALLINT field, SQLPOINTER out, SQLINTEGER room, SQLINTEGER *length, BOOL wide)
{
	descriptor *const self = enter_descriptor(given);
	const BOOL is_text = field != SQL_COLUMN_NAME && is_text_field(field);
	SQLINTEGER written = 0;
	BOOL driver_wide, whole;
	SQLRETURN result;
	awaited back = {out, room, NULL};
	if (!self)
		return SQL_INVALID_HANDLE;
	driver_wide = HAS_WIDE(self->base.driver, SQLGetDescField);
	if (!driver_wide && !HAS(self->base.driver, SQLGetDescField))
		return fail(&self->base, NO_FUNCTION);
	if (is_text) {
		if (!await_text(&back, out, room / units(wide), wide, driver_wide))
			return fail(&self->base, NO_MEMORY);
		back.room *= units(driver_wide);
	}
	result = driver_wide ? CALL_WIDE(self->base.driver, SQLGetDescField)(self->base.real, number, field, back.at, back.room, &written) :
		CALL(self->base.driver, SQLGetDescField)(self->base.real, number, field, back.at, back.room, &written);
	if (!SQL_SUCCEEDED(result) || !is_text) {
		free_memory(back.made);
		if (length)
			*length = written;
		return leave(&self->base, result);
	}
	written = give_text(&back, out, room / units(wide), written / units(driver_wide), wide, &whole);
	if (length)
		*length = written * units(wide);
	return whole || result != SQL_SUCCESS ? leave(&self->base, result) : warn(&self->base, CUT_TEXT);
}

SQLRETURN SQL_API SQLGetDescField(SQLHDESC given, SQLSMALLINT number, SQLSMALLINT field, SQLPOINTER out, SQLINTEGER room, SQLINTEGER *length)
{
	return get_field(given, number, field, out, room, length, FALSE);
}

SQLRETURN SQL_API SQLGetDescFieldW(SQLHDESC given, SQLSMALLINT number, SQLSMALLINT field, SQLPOINTER out, SQLINTEGER room, SQLINTEGER *length)
{
	return get_field(given, number, field, out, room, length, TRUE);
}

static SQLRETURN get_one(SQLHDESC given, SQLSMALLINT number, void *name, SQLSMALLINT room, SQLSMALLINT *length, SQLSMALLINT *type, SQLSMALLINT *subtype,
	SQLLEN *size, SQLSMALLINT *precision, SQLSMALLINT *scale, SQLSMALLINT *nullable, BOOL wide)
{
	descriptor *const self = enter_descriptor(given);
	SQLSMALLINT written = 0;
	BOOL driver_wide, whole;
	SQLINTEGER count;
	SQLRETURN result;
	awaited back;
	if (!self)
		return SQL_INVALID_HANDLE;
	driver_wide = HAS_WIDE(self->base.driver, SQLGetDescRec);
	if (!driver_wide && !HAS(self->base.driver, SQLGetDescRec))
		return fail(&self->base, NO_FUNCTION);
	if (!await_text(&back, name, room, wide, driver_wide))
		return fail(&self->base, NO_MEMORY);
	if (driver_wide)
		result = CALL_WIDE(self->base.driver, SQLGetDescRec)(self->base.real, number, back.at, (SQLSMALLINT)back.room, &written, type, subtype, size, precision,
			scale, nullable);
	else
		result = CALL(self->base.driver, SQLGetDescRec)(self->base.real, number, back.at, (SQLSMALLINT)back.room, &written, type, subtype, size, precision,
			scale, nullable);
	if (!SQL_SUCCEEDED(result)) {
		free_memory(back.made);
		return leave(&self->base, result);
	}
	count = give_text(&back, name, room, written, wide, &whole);
	if (length)
		*length = (SQLSMALLINT)count;
	return whole || result != SQL_SUCCESS ? leave(&self->base, result) : warn(&self->base, CUT_TEXT);
}

SQLRETURN SQL_API SQLGetDescRec(SQLHDESC given, SQLSMALLINT number, SQLCHAR *name, SQLSMALLINT room, SQLSMALLINT *length, SQLSMALLINT *type, SQLSMALLINT *subtype,
	SQLLEN *size, SQLSMALLINT *precision, SQLSMALLINT *scale, SQLSMALLINT *nullable)
{
	return get_one(given, number, name, room, length, type, subtype, size, precision, scale, nullable, FALSE);
}

SQLRETURN SQL_API SQLGetDescRecW(SQLHDESC given, SQLSMALLINT number, SQLWCHAR *name, SQLSMALLINT room, SQLSMALLINT *length, SQLSMALLINT *type,
	SQLSMALLINT *subtype, SQLLEN *size, SQLSMALLINT *precision, SQLSMALLINT *scale, SQLSMALLINT *nullable)
{
	return get_one(given, number, name, room, length, type, subtype, size, precision, scale, nullable, TRUE);
}

SQLRETURN SQL_API SQLSetDescRec(SQLHDESC given, SQLSMALLINT number, SQLSMALLINT type, SQLSMALLINT subtype, SQLLEN size, SQLSMALLINT precision, SQLSMALLINT scale,
	SQLPOINTER data, SQLLEN *length, SQLLEN *indicator)
{
	descriptor *const self = enter_descriptor(given);
	if (!self)
		return SQL_INVALID_HANDLE;
	if (!HAS(self->base.driver, SQLSetDescRec))
		return fail(&self->base, NO_FUNCTION);
	return leave(&self->base, CALL(self->base.driver, SQLSetDescRec)(self->base.real, number, type, subtype, size, precision, scale, data, length, indicator));
}

/* The driver copies between descriptors of its own; between two drivers the manager copies each record. */
SQLRETURN SQL_API SQLCopyDesc(SQLHDESC from, SQLHDESC to)
{
	static const SQLSMALLINT numbers[] = {SQL_DESC_TYPE, SQL_DESC_CONCISE_TYPE, SQL_DESC_DATETIME_INTERVAL_CODE, SQL_DESC_DATETIME_INTERVAL_PRECISION,
		SQL_DESC_NUM_PREC_RADIX, SQL_DESC_LENGTH, SQL_DESC_OCTET_LENGTH, SQL_DESC_PRECISION, SQL_DESC_SCALE, SQL_DESC_PARAMETER_TYPE,
		SQL_DESC_OCTET_LENGTH_PTR, SQL_DESC_INDICATOR_PTR, SQL_DESC_DATA_PTR};
	static const SQLSMALLINT heads[] = {SQL_DESC_ARRAY_SIZE, SQL_DESC_ARRAY_STATUS_PTR, SQL_DESC_BIND_OFFSET_PTR, SQL_DESC_BIND_TYPE, SQL_DESC_COUNT};
	descriptor *const source = enter_descriptor(from), *const self = enter_descriptor(to);
	SQLSMALLINT count = 0, number;
	SQLRETURN result;
	int index;
	if (!source || !self)
		return SQL_INVALID_HANDLE;
	if (source->base.driver == self->base.driver && HAS(self->base.driver, SQLCopyDesc))
		return leave(&self->base, CALL(self->base.driver, SQLCopyDesc)(source->base.real, self->base.real));
	for (index = 0; index < (int)ARRAYSIZE(heads); ++index) {
		SQLPOINTER value = NULL;
		if (SQL_SUCCEEDED(get_field(from, 0, heads[index], &value, SQL_IS_POINTER, NULL, TRUE)) &&
			!SQL_SUCCEEDED(result = set_field(to, 0, heads[index], value, SQL_IS_POINTER, TRUE)))
			return result;
		if (heads[index] == SQL_DESC_COUNT)
			count = (SQLSMALLINT)(LONG_PTR)value;
	}
	for (number = 1; number <= count; ++number)
		for (index = 0; index < (int)ARRAYSIZE(numbers); ++index) {
			SQLPOINTER value = NULL;
			if (SQL_SUCCEEDED(get_field(from, number, numbers[index], &value, SQL_IS_POINTER, NULL, TRUE)))
				set_field(to, number, numbers[index], value, SQL_IS_POINTER, TRUE);
		}
	return leave(&self->base, SQL_SUCCESS);
}

/* ---- what the driver would send ---- */

static SQLRETURN translate(SQLHDBC given, const void *text, SQLINTEGER text_length, void *out, SQLINTEGER room, SQLINTEGER *length, BOOL wide)
{
	connection *const self = enter_line(given);
	SQLINTEGER written = 0;
	BOOL driver_wide, whole;
	SQLRETURN result;
	awaited back;
	passed in;
	if (!self)
		return SQL_INVALID_HANDLE;
	if (!self->connected)
		return fail(&self->base, NOT_CONNECTED);
	if (!text)
		return fail(&self->base, BAD_NULL);
	if ((text_length < 0 && text_length != SQL_NTS) || room < 0)
		return fail(&self->base, BAD_LENGTH);
	driver_wide = HAS_WIDE(self->base.driver, SQLNativeSql);
	if (!driver_wide && !HAS(self->base.driver, SQLNativeSql))
		return fail(&self->base, NO_FUNCTION);
	if (!pass_text(&in, text, text_length, wide, driver_wide) || !await_text(&back, out, room, wide, driver_wide)) {
		drop_text(&in);
		return fail(&self->base, NO_MEMORY);
	}
	result = driver_wide ? CALL_WIDE(self->base.driver, SQLNativeSql)(self->base.real, in.text, in.length, back.at, back.room, &written) :
		CALL(self->base.driver, SQLNativeSql)(self->base.real, in.text, in.length, back.at, back.room, &written);
	drop_text(&in);
	if (!SQL_SUCCEEDED(result)) {
		free_memory(back.made);
		return leave(&self->base, result);
	}
	written = give_text(&back, out, room, written, wide, &whole);
	if (length)
		*length = written;
	return whole || result != SQL_SUCCESS ? leave(&self->base, result) : warn(&self->base, CUT_TEXT);
}

SQLRETURN SQL_API SQLNativeSql(SQLHDBC given, SQLCHAR *text, SQLINTEGER text_length, SQLCHAR *out, SQLINTEGER room, SQLINTEGER *length)
{
	return translate(given, text, text_length, out, room, length, FALSE);
}

SQLRETURN SQL_API SQLNativeSqlW(SQLHDBC given, SQLWCHAR *text, SQLINTEGER text_length, SQLWCHAR *out, SQLINTEGER room, SQLINTEGER *length)
{
	return translate(given, text, text_length, out, room, length, TRUE);
}
