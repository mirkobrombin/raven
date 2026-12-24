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
