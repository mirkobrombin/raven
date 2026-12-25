/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msdasql component: columns, as ODBC describes them and as OLE DB wants to hear of them. */
#include "provider.h"

DBTYPE type_of_sql(SQLSMALLINT type, BOOL unsigned_value)
{
	switch (type) {
	case SQL_CHAR: case SQL_VARCHAR: case SQL_LONGVARCHAR:
		return DBTYPE_STR;
	case SQL_WCHAR: case SQL_WVARCHAR: case SQL_WLONGVARCHAR:
		return DBTYPE_WSTR;
	case SQL_DECIMAL: case SQL_NUMERIC:
		return DBTYPE_NUMERIC;
	case SQL_BIT:
		return DBTYPE_BOOL;
	case SQL_TINYINT:
		return unsigned_value ? DBTYPE_UI1 : DBTYPE_I1;
	case SQL_SMALLINT:
		return unsigned_value ? DBTYPE_UI2 : DBTYPE_I2;
	case SQL_INTEGER:
		return unsigned_value ? DBTYPE_UI4 : DBTYPE_I4;
	case SQL_BIGINT:
		return unsigned_value ? DBTYPE_UI8 : DBTYPE_I8;
	case SQL_REAL:
		return DBTYPE_R4;
	case SQL_FLOAT: case SQL_DOUBLE:
		return DBTYPE_R8;
	case SQL_BINARY: case SQL_VARBINARY: case SQL_LONGVARBINARY:
		return DBTYPE_BYTES;
	case SQL_DATE: case SQL_TYPE_DATE:
		return DBTYPE_DBDATE;
	case SQL_TIME: case SQL_TYPE_TIME:
		return DBTYPE_DBTIME;
	case SQL_TIMESTAMP: case SQL_TYPE_TIMESTAMP:
		return DBTYPE_DBTIMESTAMP;
	case SQL_GUID:
		return DBTYPE_GUID;
	}
	return DBTYPE_WSTR;
}

/* How a value of the type goes through ODBC. Texts go as UTF-16 and exact numbers as text. */
void sql_of_type(DBTYPE type, SQLSMALLINT *c_type, SQLSMALLINT *sql_type)
{
	static const struct {
		DBTYPE type;
		SQLSMALLINT c_type, sql_type;
	} types[] = {
		{DBTYPE_I1, SQL_C_STINYINT, SQL_TINYINT}, {DBTYPE_UI1, SQL_C_UTINYINT, SQL_TINYINT}, {DBTYPE_I2, SQL_C_SSHORT, SQL_SMALLINT},
		{DBTYPE_UI2, SQL_C_USHORT, SQL_SMALLINT}, {DBTYPE_I4, SQL_C_SLONG, SQL_INTEGER}, {DBTYPE_ERROR, SQL_C_SLONG, SQL_INTEGER},
		{DBTYPE_UI4, SQL_C_ULONG, SQL_INTEGER}, {DBTYPE_I8, SQL_C_SBIGINT, SQL_BIGINT}, {DBTYPE_UI8, SQL_C_UBIGINT, SQL_BIGINT},
		{DBTYPE_R4, SQL_C_FLOAT, SQL_REAL}, {DBTYPE_R8, SQL_C_DOUBLE, SQL_DOUBLE}, {DBTYPE_BOOL, SQL_C_BIT, SQL_BIT},
		{DBTYPE_NUMERIC, SQL_C_WCHAR, SQL_DECIMAL}, {DBTYPE_DECIMAL, SQL_C_WCHAR, SQL_DECIMAL}, {DBTYPE_CY, SQL_C_WCHAR, SQL_DECIMAL},
		{DBTYPE_BYTES, SQL_C_BINARY, SQL_VARBINARY}, {DBTYPE_GUID, SQL_C_GUID, SQL_GUID}, {DBTYPE_DBDATE, SQL_C_TYPE_DATE, SQL_TYPE_DATE},
		{DBTYPE_DBTIME, SQL_C_TYPE_TIME, SQL_TYPE_TIME}, {DBTYPE_DBTIMESTAMP, SQL_C_TYPE_TIMESTAMP, SQL_TYPE_TIMESTAMP},
		{DBTYPE_DATE, SQL_C_TYPE_TIMESTAMP, SQL_TYPE_TIMESTAMP}, {DBTYPE_FILETIME, SQL_C_TYPE_TIMESTAMP, SQL_TYPE_TIMESTAMP},
		{DBTYPE_STR, SQL_C_WCHAR, SQL_VARCHAR},
	};
	int index;
	for (index = 0; index < (int)ARRAYSIZE(types); ++index)
		if (types[index].type == type) {
			*c_type = types[index].c_type;
			*sql_type = types[index].sql_type;
			return;
		}
	*c_type = SQL_C_WCHAR;
	*sql_type = SQL_WVARCHAR;
}

WCHAR *copy_text(const WCHAR *text)
{
	WCHAR *const made = text ? allocate((lstrlenW(text) + 1) * sizeof(WCHAR)) : NULL;
	if (made)
		lstrcpyW(made, text);
	return made;
}

static LONG number_attribute(SQLHSTMT from, SQLUSMALLINT place, SQLUSMALLINT which, LONG otherwise)
{
	SQLLEN value = 0;
	SQLSMALLINT length;
	return SQL_SUCCEEDED(SQLColAttributeW(from, place, which, NULL, 0, &length, &value)) ? (LONG)value : otherwise;
}

static WCHAR *text_attribute(SQLHSTMT from, SQLUSMALLINT place, SQLUSMALLINT which)
{
	WCHAR text[260] = L"";
	SQLSMALLINT length = 0;
	SQLLEN value;
	return SQL_SUCCEEDED(SQLColAttributeW(from, place, which, text, sizeof text, &length, &value)) && *text ? copy_text(text) : NULL;
}
