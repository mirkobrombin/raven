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

HRESULT read_columns(statement *from, column **out, int *count)
{
	SQLSMALLINT amount = 0;
	int index;
	*out = NULL;
	*count = 0;
	if (!SQL_SUCCEEDED(SQLNumResultCols(from->handle, &amount)))
		return fail(SQL_HANDLE_STMT, from->handle, &IID_ICommand);
	if (!amount)
		return S_OK;
	if (!(*out = allocate(amount * sizeof **out)))
		return E_OUTOFMEMORY;
	*count = amount;
	for (index = 0; index < amount; ++index) {
		column *const made = *out + index;
		const SQLUSMALLINT place = (SQLUSMALLINT)(index + 1);
		WCHAR name[260] = L"";
		SQLSMALLINT type = 0, length = 0, digits = 0, nullable = SQL_NULLABLE_UNKNOWN;
		SQLULEN size = 0;
		LONG updatable;
		if (!SQL_SUCCEEDED(SQLDescribeColW(from->handle, place, name, ARRAYSIZE(name), &length, &type, &size, &digits, &nullable))) {
			const HRESULT status = fail(SQL_HANDLE_STMT, from->handle, &IID_ICommand);
			free_columns(*out, amount);
			*out = NULL;
			*count = 0;
			return status;
		}
		made->name = copy_text(name);
		made->type = type_of_sql(type, number_attribute(from->handle, place, SQL_DESC_UNSIGNED, SQL_FALSE) == SQL_TRUE);
		made->size = size;
		made->precision = made->scale = 0xff;
		made->flags = nullable == SQL_NO_NULLS ? 0 : DBCOLUMNFLAGS_ISNULLABLE | DBCOLUMNFLAGS_MAYBENULL;
		if (type == SQL_LONGVARCHAR || type == SQL_WLONGVARCHAR || type == SQL_LONGVARBINARY)
			made->flags |= DBCOLUMNFLAGS_ISLONG | DBCOLUMNFLAGS_MAYDEFER;
		else if (type != SQL_VARCHAR && type != SQL_WVARCHAR && type != SQL_VARBINARY)
			made->flags |= DBCOLUMNFLAGS_ISFIXEDLENGTH;
		switch (made->type) {
		case DBTYPE_NUMERIC:
			made->precision = (BYTE)min(size, 38);
			made->scale = (BYTE)digits;
			made->size = sizeof(DB_NUMERIC);
			break;
		case DBTYPE_DBTIMESTAMP:
			made->precision = (BYTE)size;
			made->scale = (BYTE)digits;
			made->size = sizeof(DBTIMESTAMP);
			break;
		case DBTYPE_I1: case DBTYPE_UI1:
			made->precision = 3;
			made->size = 1;
			break;
		case DBTYPE_I2: case DBTYPE_UI2:
			made->precision = 5;
			made->size = 2;
			break;
		case DBTYPE_I4: case DBTYPE_UI4:
			made->precision = 10;
			made->size = 4;
			break;
		case DBTYPE_I8: case DBTYPE_UI8:
			made->precision = made->type == DBTYPE_I8 ? 19 : 20;
			made->size = 8;
			break;
		case DBTYPE_R4:
			made->precision = 7;
			made->size = 4;
			break;
		case DBTYPE_R8:
			made->precision = 15;
			made->size = 8;
			break;
		case DBTYPE_BOOL:
			made->size = 2;
			break;
		case DBTYPE_DBDATE: case DBTYPE_DBTIME:
			made->size = 6;
			break;
		case DBTYPE_GUID:
			made->size = 16;
			break;
		default:
			/* A driver that does not know the longest value says 0. */
			if (!size)
				made->size = made->type == DBTYPE_WSTR ? 0x3fffffff : 0x7fffffff;
		}
		updatable = number_attribute(from->handle, place, SQL_DESC_UPDATABLE, SQL_ATTR_READWRITE_UNKNOWN);
		made->flags |= updatable == SQL_ATTR_WRITE ? DBCOLUMNFLAGS_WRITE : updatable == SQL_ATTR_READONLY ? 0 : DBCOLUMNFLAGS_WRITEUNKNOWN;
		made->automatic = number_attribute(from->handle, place, SQL_DESC_AUTO_UNIQUE_VALUE, SQL_FALSE) == SQL_TRUE;
		made->base_name = text_attribute(from->handle, place, SQL_DESC_BASE_COLUMN_NAME);
		made->base_table = text_attribute(from->handle, place, SQL_DESC_BASE_TABLE_NAME);
		made->base_schema = text_attribute(from->handle, place, SQL_DESC_SCHEMA_NAME);
		made->base_catalog = text_attribute(from->handle, place, SQL_DESC_CATALOG_NAME);
	}
	return S_OK;
}

void free_columns(column *columns, int count)
{
	int index;
	for (index = 0; index < count; ++index) {
		release_memory(columns[index].name);
		release_memory(columns[index].base_name);
		release_memory(columns[index].base_table);
		release_memory(columns[index].base_schema);
		release_memory(columns[index].base_catalog);
	}
	release_memory(columns);
}

HRESULT column_info(const column *columns, int count, DBORDINAL *out_count, DBCOLUMNINFO **out, OLECHAR **texts)
{
	size_t letters = 1;
	WCHAR *text;
	int index;
	if (!out_count || !out || !texts)
		return E_INVALIDARG;
	*out_count = 0;
	*out = NULL;
	*texts = NULL;
	if (!count)
		return S_OK;
	for (index = 0; index < count; ++index)
		letters += lstrlenW(columns[index].name ? columns[index].name : L"") + 1;
	*out = CoTaskMemAlloc(count * sizeof **out);
	text = *texts = CoTaskMemAlloc(letters * sizeof(WCHAR));
	if (!*out || !text) {
		CoTaskMemFree(*out);
		CoTaskMemFree(text);
		*out = NULL;
		*texts = NULL;
		return E_OUTOFMEMORY;
	}
	ZeroMemory(*out, count * sizeof **out);
	for (index = 0; index < count; ++index) {
		DBCOLUMNINFO *const info = *out + index;
		info->pwszName = lstrcpyW(text, columns[index].name ? columns[index].name : L"");
		text += lstrlenW(text) + 1;
		info->iOrdinal = index + 1;
		info->dwFlags = columns[index].flags;
		info->ulColumnSize = columns[index].size;
		info->wType = columns[index].type;
		info->bPrecision = columns[index].precision;
		info->bScale = columns[index].scale;
		if (columns[index].id) {
			info->columnid = *columns[index].id;
		} else {
			info->columnid.eKind = DBKIND_NAME;
			info->columnid.uName.pwszName = info->pwszName;
		}
	}
	*out_count = count;
	return S_OK;
}

HRESULT map_columns(const column *columns, int count, DBORDINAL id_count, const DBID *ids, DBORDINAL *out)
{
	DBORDINAL each, good = 0;
	int index;
	if (id_count && (!ids || !out))
		return E_INVALIDARG;
	for (each = 0; each < id_count; ++each) {
		out[each] = DB_INVALIDCOLUMN;
		for (index = 0; index < count && out[each] == DB_INVALIDCOLUMN; ++index) {
			const DBID *const own = columns[index].id;
			if (own ? ids[each].eKind == own->eKind && IsEqualGUID(&ids[each].uGuid.guid, &own->uGuid.guid) && ids[each].uName.ulPropid == own->uName.ulPropid :
				ids[each].eKind == DBKIND_NAME && ids[each].uName.pwszName && !lstrcmpW(ids[each].uName.pwszName, columns[index].name))
				out[each] = index + 1;
		}
		good += out[each] != DB_INVALIDCOLUMN;
	}
	return good == id_count ? S_OK : good ? DB_S_ERRORSOCCURRED : DB_E_ERRORSOCCURRED;
}
