/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msdasql component: what the database says of its tables, columns, keys, indexes, procedures and types, as rowsets in memory. The
 * catalog functions of ODBC answer; each schema says which of their columns goes where. */
#include "provider.h"

/* How a value of ODBC becomes one of OLE DB. */
typedef enum {
	AS_IS, IS_THERE, OF_TYPE, FLAGS, LENGTH_OF_TEXT, OCTETS, DIGITS, SCALE, SCALE_OF_TIME, ONE_MORE, DIRECTION, RULE, NOT, IS_CLUSTERED, INDEX_TYPE,
	DIRECTION_OF_SORT, IS_LONG, IS_FIXED, IS_TRUE
} change;

typedef struct {
	const WCHAR *name;
	DBTYPE type;
	/* The column of ODBC, from 1; 0 for what ODBC does not know. */
	BYTE from;
	BYTE how;
} field;

#define UNKNOWN_IDS(prefix) {prefix L"_GUID", DBTYPE_GUID}, {prefix L"_PROPID", DBTYPE_UI4}

static const field catalogs[] = {{L"CATALOG_NAME", DBTYPE_WSTR, 1}, {L"DESCRIPTION", DBTYPE_WSTR}};

static const field schemata[] = {
	{L"CATALOG_NAME", DBTYPE_WSTR, 1}, {L"SCHEMA_NAME", DBTYPE_WSTR, 2}, {L"SCHEMA_OWNER", DBTYPE_WSTR}, {L"DEFAULT_CHARACTER_SET_CATALOG", DBTYPE_WSTR},
	{L"DEFAULT_CHARACTER_SET_SCHEMA", DBTYPE_WSTR}, {L"DEFAULT_CHARACTER_SET_NAME", DBTYPE_WSTR},
};

static const field tables[] = {
	{L"TABLE_CATALOG", DBTYPE_WSTR, 1}, {L"TABLE_SCHEMA", DBTYPE_WSTR, 2}, {L"TABLE_NAME", DBTYPE_WSTR, 3}, {L"TABLE_TYPE", DBTYPE_WSTR, 4},
	{L"TABLE_GUID", DBTYPE_GUID}, {L"DESCRIPTION", DBTYPE_WSTR, 5}, {L"TABLE_PROPID", DBTYPE_UI4}, {L"DATE_CREATED", DBTYPE_DATE},
	{L"DATE_MODIFIED", DBTYPE_DATE},
};

static const field columns[] = {
	{L"TABLE_CATALOG", DBTYPE_WSTR, 1}, {L"TABLE_SCHEMA", DBTYPE_WSTR, 2}, {L"TABLE_NAME", DBTYPE_WSTR, 3}, {L"COLUMN_NAME", DBTYPE_WSTR, 4},
	UNKNOWN_IDS(L"COLUMN"), {L"ORDINAL_POSITION", DBTYPE_UI4, 17}, {L"COLUMN_HASDEFAULT", DBTYPE_BOOL, 13, IS_THERE},
	{L"COLUMN_DEFAULT", DBTYPE_WSTR, 13}, {L"COLUMN_FLAGS", DBTYPE_UI4, 11, FLAGS}, {L"IS_NULLABLE", DBTYPE_BOOL, 11, IS_TRUE},
	{L"DATA_TYPE", DBTYPE_UI2, 5, OF_TYPE}, {L"TYPE_GUID", DBTYPE_GUID}, {L"CHARACTER_MAXIMUM_LENGTH", DBTYPE_UI4, 7, LENGTH_OF_TEXT},
	{L"CHARACTER_OCTET_LENGTH", DBTYPE_UI4, 16, OCTETS}, {L"NUMERIC_PRECISION", DBTYPE_UI2, 7, DIGITS}, {L"NUMERIC_SCALE", DBTYPE_I2, 9, SCALE},
	{L"DATETIME_PRECISION", DBTYPE_UI4, 9, SCALE_OF_TIME}, {L"CHARACTER_SET_CATALOG", DBTYPE_WSTR}, {L"CHARACTER_SET_SCHEMA", DBTYPE_WSTR},
	{L"CHARACTER_SET_NAME", DBTYPE_WSTR}, {L"COLLATION_CATALOG", DBTYPE_WSTR}, {L"COLLATION_SCHEMA", DBTYPE_WSTR}, {L"COLLATION_NAME", DBTYPE_WSTR},
	{L"DOMAIN_CATALOG", DBTYPE_WSTR}, {L"DOMAIN_SCHEMA", DBTYPE_WSTR}, {L"DOMAIN_NAME", DBTYPE_WSTR}, {L"DESCRIPTION", DBTYPE_WSTR, 12},
};

static const field primary_keys[] = {
	{L"TABLE_CATALOG", DBTYPE_WSTR, 1}, {L"TABLE_SCHEMA", DBTYPE_WSTR, 2}, {L"TABLE_NAME", DBTYPE_WSTR, 3}, {L"COLUMN_NAME", DBTYPE_WSTR, 4},
	UNKNOWN_IDS(L"COLUMN"), {L"ORDINAL", DBTYPE_UI4, 5}, {L"PK_NAME", DBTYPE_WSTR, 6},
};

static const field foreign_keys[] = {
	{L"PK_TABLE_CATALOG", DBTYPE_WSTR, 1}, {L"PK_TABLE_SCHEMA", DBTYPE_WSTR, 2}, {L"PK_TABLE_NAME", DBTYPE_WSTR, 3}, {L"PK_COLUMN_NAME", DBTYPE_WSTR, 4},
	UNKNOWN_IDS(L"PK_COLUMN"), {L"FK_TABLE_CATALOG", DBTYPE_WSTR, 5}, {L"FK_TABLE_SCHEMA", DBTYPE_WSTR, 6}, {L"FK_TABLE_NAME", DBTYPE_WSTR, 7},
	{L"FK_COLUMN_NAME", DBTYPE_WSTR, 8}, UNKNOWN_IDS(L"FK_COLUMN"), {L"ORDINAL", DBTYPE_UI4, 9}, {L"UPDATE_RULE", DBTYPE_WSTR, 10, RULE},
	{L"DELETE_RULE", DBTYPE_WSTR, 11, RULE}, {L"PK_NAME", DBTYPE_WSTR, 13}, {L"FK_NAME", DBTYPE_WSTR, 12}, {L"DEFERRABILITY", DBTYPE_I2, 14},
};

static const field indexes[] = {
	{L"TABLE_CATALOG", DBTYPE_WSTR, 1}, {L"TABLE_SCHEMA", DBTYPE_WSTR, 2}, {L"TABLE_NAME", DBTYPE_WSTR, 3}, {L"INDEX_CATALOG", DBTYPE_WSTR, 1},
	{L"INDEX_SCHEMA", DBTYPE_WSTR, 2}, {L"INDEX_NAME", DBTYPE_WSTR, 6}, {L"PRIMARY_KEY", DBTYPE_BOOL}, {L"UNIQUE", DBTYPE_BOOL, 4, NOT},
	{L"CLUSTERED", DBTYPE_BOOL, 7, IS_CLUSTERED}, {L"TYPE", DBTYPE_UI2, 7, INDEX_TYPE}, {L"FILL_FACTOR", DBTYPE_I4}, {L"INITIAL_SIZE", DBTYPE_I4},
	{L"NULLS", DBTYPE_I4}, {L"SORT_BOOKMARKS", DBTYPE_BOOL}, {L"AUTO_UPDATE", DBTYPE_BOOL}, {L"NULL_COLLATION", DBTYPE_I4},
	{L"ORDINAL_POSITION", DBTYPE_UI4, 8}, {L"COLUMN_NAME", DBTYPE_WSTR, 9}, UNKNOWN_IDS(L"COLUMN"), {L"COLLATION", DBTYPE_I2, 10, DIRECTION_OF_SORT},
	{L"CARDINALITY", DBTYPE_UI4, 11}, {L"PAGES", DBTYPE_I4, 12}, {L"FILTER_CONDITION", DBTYPE_WSTR, 13}, {L"INTEGRATED", DBTYPE_BOOL},
};

static const field procedures[] = {
	{L"PROCEDURE_CATALOG", DBTYPE_WSTR, 1}, {L"PROCEDURE_SCHEMA", DBTYPE_WSTR, 2}, {L"PROCEDURE_NAME", DBTYPE_WSTR, 3},
	{L"PROCEDURE_TYPE", DBTYPE_I2, 8, ONE_MORE}, {L"PROCEDURE_DEFINITION", DBTYPE_WSTR}, {L"DESCRIPTION", DBTYPE_WSTR, 7},
	{L"DATE_CREATED", DBTYPE_DATE}, {L"DATE_MODIFIED", DBTYPE_DATE},
};

static const field procedure_parameters[] = {
	{L"PROCEDURE_CATALOG", DBTYPE_WSTR, 1}, {L"PROCEDURE_SCHEMA", DBTYPE_WSTR, 2}, {L"PROCEDURE_NAME", DBTYPE_WSTR, 3}, {L"PARAMETER_NAME", DBTYPE_WSTR, 4},
	{L"ORDINAL_POSITION", DBTYPE_UI2, 18}, {L"PARAMETER_TYPE", DBTYPE_UI2, 5, DIRECTION}, {L"PARAMETER_HASDEFAULT", DBTYPE_BOOL, 14, IS_THERE},
	{L"PARAMETER_DEFAULT", DBTYPE_WSTR, 14}, {L"IS_NULLABLE", DBTYPE_BOOL, 12, IS_TRUE}, {L"DATA_TYPE", DBTYPE_UI2, 6, OF_TYPE},
	{L"CHARACTER_MAXIMUM_LENGTH", DBTYPE_UI4, 8, LENGTH_OF_TEXT}, {L"CHARACTER_OCTET_LENGTH", DBTYPE_UI4, 17, OCTETS},
	{L"NUMERIC_PRECISION", DBTYPE_UI2, 8, DIGITS}, {L"NUMERIC_SCALE", DBTYPE_I2, 10, SCALE}, {L"DESCRIPTION", DBTYPE_WSTR, 13},
	{L"TYPE_NAME", DBTYPE_WSTR, 7}, {L"LOCAL_TYPE_NAME", DBTYPE_WSTR, 7},
};

static const field provider_types[] = {
	{L"TYPE_NAME", DBTYPE_WSTR, 1}, {L"DATA_TYPE", DBTYPE_UI2, 2, OF_TYPE}, {L"COLUMN_SIZE", DBTYPE_UI4, 3}, {L"LITERAL_PREFIX", DBTYPE_WSTR, 4},
	{L"LITERAL_SUFFIX", DBTYPE_WSTR, 5}, {L"CREATE_PARAMS", DBTYPE_WSTR, 6}, {L"IS_NULLABLE", DBTYPE_BOOL, 7, IS_TRUE},
	{L"CASE_SENSITIVE", DBTYPE_BOOL, 8, IS_TRUE}, {L"SEARCHABLE", DBTYPE_UI4, 9, ONE_MORE}, {L"UNSIGNED_ATTRIBUTE", DBTYPE_BOOL, 10, IS_TRUE},
	{L"FIXED_PREC_SCALE", DBTYPE_BOOL, 11, IS_TRUE}, {L"AUTO_UNIQUE_VALUE", DBTYPE_BOOL, 12, IS_TRUE}, {L"LOCAL_TYPE_NAME", DBTYPE_WSTR, 13},
	{L"MINIMUM_SCALE", DBTYPE_I2, 14}, {L"MAXIMUM_SCALE", DBTYPE_I2, 15}, {L"GUID", DBTYPE_GUID}, {L"TYPELIB", DBTYPE_WSTR}, {L"VERSION", DBTYPE_WSTR},
	{L"IS_LONG", DBTYPE_BOOL, 2, IS_LONG}, {L"BEST_MATCH", DBTYPE_BOOL}, {L"IS_FIXEDLENGTH", DBTYPE_BOOL, 2, IS_FIXED},
};

enum { MOST_FIELDS = 32, MOST_COLUMNS = 19, LONGEST = 1024 };

static const struct {
	const GUID *id;
	const field *fields;
	BYTE count, columns, type_at, unsigned_at;
	/* The fields a consumer may restrict, in OLE DB's order. */
	BYTE restricted[6], restrictions;
} schemas[] = {
	{&DBSCHEMA_TABLES, tables, ARRAYSIZE(tables), 5, 0, 0, {0, 1, 2, 3}, 4},
	{&DBSCHEMA_COLUMNS, columns, ARRAYSIZE(columns), 18, 5, 0, {0, 1, 2, 3}, 4},
	{&DBSCHEMA_PROVIDER_TYPES, provider_types, ARRAYSIZE(provider_types), 19, 2, 10, {1, 19}, 2},
	{&DBSCHEMA_CATALOGS, catalogs, ARRAYSIZE(catalogs), 5, 0, 0, {0}, 1},
	{&DBSCHEMA_SCHEMATA, schemata, ARRAYSIZE(schemata), 5, 0, 0, {0, 1, 2}, 3},
	{&DBSCHEMA_PRIMARY_KEYS, primary_keys, ARRAYSIZE(primary_keys), 6, 0, 0, {0, 1, 2}, 3},
	{&DBSCHEMA_FOREIGN_KEYS, foreign_keys, ARRAYSIZE(foreign_keys), 14, 0, 0, {0, 1, 2, 6, 7, 8}, 6},
	{&DBSCHEMA_INDEXES, indexes, ARRAYSIZE(indexes), 13, 0, 0, {0, 1, 5, 9, 2}, 5},
	{&DBSCHEMA_PROCEDURES, procedures, ARRAYSIZE(procedures), 8, 0, 0, {0, 1, 2, 3}, 4},
	{&DBSCHEMA_PROCEDURE_PARAMETERS, procedure_parameters, ARRAYSIZE(procedure_parameters), 19, 6, 0, {0, 1, 2, 3}, 4},
};

HRESULT list_schemas(ULONG *count, GUID **out, ULONG **restrictions)
{
	int index;
	*count = 0;
	*out = CoTaskMemAlloc(ARRAYSIZE(schemas) * sizeof **out);
	if (restrictions)
		*restrictions = CoTaskMemAlloc(ARRAYSIZE(schemas) * sizeof **restrictions);
	if (!*out || (restrictions && !*restrictions)) {
		CoTaskMemFree(*out);
		*out = NULL;
		return E_OUTOFMEMORY;
	}
	for (index = 0; index < (int)ARRAYSIZE(schemas); ++index) {
		(*out)[index] = *schemas[index].id;
		if (restrictions)
			(*restrictions)[index] = (1 << schemas[index].restrictions) - 1;
	}
	*count = ARRAYSIZE(schemas);
	return S_OK;
}

static LONG number_of(const WCHAR *text)
{
	const BOOL minus = *text == '-';
	LONGLONG value = 0;
	for (text += minus; *text >= '0' && *text <= '9' && value < 0x100000000; ++text)
		value = value * 10 + *text - '0';
	return (LONG)(minus ? -value : min(value, 0x7fffffff));
}

static BOOL is_text(DBTYPE type) { return type == DBTYPE_STR || type == DBTYPE_WSTR; }

static BOOL is_long(LONG type) { return type == SQL_LONGVARCHAR || type == SQL_WLONGVARCHAR || type == SQL_LONGVARBINARY; }

static BOOL is_fixed(LONG type) { return !is_long(type) && type != SQL_VARCHAR && type != SQL_WVARCHAR && type != SQL_VARBINARY; }

/* Makes the value of a field from the text ODBC gave for its column, or leaves it empty. */
static void change_value(const field *which, const WCHAR *text, BOOL there, LONG sql_type, DBTYPE type, cell *out)
{
	static const WCHAR *const rules[] = {L"CASCADE", L"RESTRICT", L"SET NULL", L"NO ACTION", L"SET DEFAULT"};
	const LONG number = there ? number_of(text) : 0;
	const BOOL texts = is_text(type), bytes = type == DBTYPE_BYTES, time = type >= DBTYPE_DBDATE && type <= DBTYPE_DBTIMESTAMP;
	out->type = which->type;
	out->text = text;
	out->number = number;
	out->null = !there;
	switch (which->how) {
	case AS_IS:
		break;
	case IS_THERE:
		out->number = there;
		out->null = FALSE;
		break;
	case OF_TYPE:
		out->number = type;
		break;
	case FLAGS:
		out->number = DBCOLUMNFLAGS_WRITEUNKNOWN | (number == SQL_NO_NULLS ? 0 : DBCOLUMNFLAGS_ISNULLABLE | DBCOLUMNFLAGS_MAYBENULL) |
			(is_long(sql_type) ? DBCOLUMNFLAGS_ISLONG | DBCOLUMNFLAGS_MAYDEFER : is_fixed(sql_type) ? DBCOLUMNFLAGS_ISFIXEDLENGTH : 0);
		out->null = FALSE;
		break;
	case LENGTH_OF_TEXT: case OCTETS:
		out->null = !there || !(texts || bytes);
		break;
	case DIGITS:
		out->null = !there || texts || bytes || time || type == DBTYPE_GUID || type == DBTYPE_BOOL;
		break;
	case SCALE:
		out->null = !there || type != DBTYPE_NUMERIC;
		break;
	case SCALE_OF_TIME:
		out->null = !there || !time;
		break;
	case ONE_MORE:
		out->number = number + 1;
		break;
	case DIRECTION:
		out->number = number == SQL_PARAM_INPUT ? DBPARAMTYPE_INPUT : number == SQL_PARAM_INPUT_OUTPUT ? DBPARAMTYPE_INPUTOUTPUT :
			number == SQL_RETURN_VALUE ? DBPARAMTYPE_RETURNVALUE : DBPARAMTYPE_OUTPUT;
		break;
	case RULE:
		out->text = there && number >= 0 && number < (LONG)ARRAYSIZE(rules) ? rules[number] : NULL;
		break;
	case NOT:
		out->number = !number;
		break;
	case IS_CLUSTERED:
		out->number = number == SQL_INDEX_CLUSTERED;
		break;
	case INDEX_TYPE:
		out->number = number == SQL_INDEX_HASHED ? DBPROPVAL_IT_HASH : number == SQL_INDEX_OTHER ? DBPROPVAL_IT_OTHER : DBPROPVAL_IT_BTREE;
		break;
	case DIRECTION_OF_SORT:
		out->number = there && *text == 'D' ? DB_COLLATION_DESC : DB_COLLATION_ASC;
		break;
	case IS_LONG:
		out->number = is_long(sql_type);
		break;
	case IS_FIXED:
		out->number = is_fixed(sql_type);
		break;
	case IS_TRUE:
		out->number = number == 1;
		out->null = !there || number == SQL_NULLABLE_UNKNOWN;
		break;
	}
}

/* Asks ODBC, with the restrictions as patterns: those with a wildcard in them are compared again. */
static SQLRETURN ask(SQLHSTMT from, REFGUID schema, WCHAR *const *names)
{
	WCHAR every[] = L"%", nothing[] = L"";
	if (IsEqualGUID(schema, &DBSCHEMA_TABLES))
		return SQLTablesW(from, names[0], SQL_NTS, names[1], SQL_NTS, names[2], SQL_NTS, names[3], SQL_NTS);
	if (IsEqualGUID(schema, &DBSCHEMA_COLUMNS))
		return SQLColumnsW(from, names[0], SQL_NTS, names[1], SQL_NTS, names[2], SQL_NTS, names[3], SQL_NTS);
	if (IsEqualGUID(schema, &DBSCHEMA_PROVIDER_TYPES))
		return SQLGetTypeInfoW(from, SQL_ALL_TYPES);
	if (IsEqualGUID(schema, &DBSCHEMA_CATALOGS))
		return SQLTablesW(from, every, SQL_NTS, nothing, SQL_NTS, nothing, SQL_NTS, nothing, SQL_NTS);
	if (IsEqualGUID(schema, &DBSCHEMA_SCHEMATA))
		return SQLTablesW(from, nothing, SQL_NTS, every, SQL_NTS, nothing, SQL_NTS, nothing, SQL_NTS);
	if (IsEqualGUID(schema, &DBSCHEMA_PRIMARY_KEYS))
		return SQLPrimaryKeysW(from, names[0], SQL_NTS, names[1], SQL_NTS, names[2], SQL_NTS);
	if (IsEqualGUID(schema, &DBSCHEMA_FOREIGN_KEYS))
		return SQLForeignKeysW(from, names[0], SQL_NTS, names[1], SQL_NTS, names[2], SQL_NTS, names[3], SQL_NTS, names[4], SQL_NTS, names[5], SQL_NTS);
	if (IsEqualGUID(schema, &DBSCHEMA_INDEXES))
		return SQLStatisticsW(from, names[0], SQL_NTS, names[1], SQL_NTS, names[4], SQL_NTS, SQL_INDEX_ALL, SQL_QUICK);
	if (IsEqualGUID(schema, &DBSCHEMA_PROCEDURES))
		return SQLProceduresW(from, names[0], SQL_NTS, names[1], SQL_NTS, names[2], SQL_NTS);
	return SQLProcedureColumnsW(from, names[0], SQL_NTS, names[1], SQL_NTS, names[2], SQL_NTS, names[3], SQL_NTS);
}

/* Whether a row is one of those the consumer asked for. A field ODBC left empty is not held against it. */
static BOOL matches(const cell *cells, const BYTE *restricted, ULONG count, const VARIANT *restrictions)
{
	ULONG index;
	for (index = 0; index < count; ++index) {
		const cell *const own = cells + restricted[index];
		VARIANT wanted;
		BOOL same = TRUE;
		if (V_VT(restrictions + index) == VT_EMPTY || V_VT(restrictions + index) == VT_NULL || own->null)
			continue;
		VariantInit(&wanted);
		if (SUCCEEDED(VariantChangeType(&wanted, (VARIANT *)(restrictions + index), 0, own->type == DBTYPE_WSTR ? VT_BSTR : VT_I4)))
			same = own->type != DBTYPE_WSTR ? own->number == V_I4(&wanted) || (own->type == DBTYPE_BOOL && !own->number == !V_I4(&wanted)) :
				!own->text || !lstrcmpiW(own->text, V_BSTR(&wanted) ? V_BSTR(&wanted) : L"");
		VariantClear(&wanted);
		if (!same)
			return FALSE;
	}
	return TRUE;
}

/* The columns of a schema's rowset. */
static column *make_columns(const field *fields, int count)
{
	column *const made = allocate(count * sizeof *made);
	int index;
	for (index = 0; made && index < count; ++index) {
		const DBTYPE type = fields[index].type;
		made[index].name = copy_text(fields[index].name);
		made[index].type = type;
		made[index].size = type == DBTYPE_WSTR ? LONGEST : type == DBTYPE_GUID ? 16 : type == DBTYPE_DATE ? 8 : type == DBTYPE_UI4 || type == DBTYPE_I4 ? 4 : 2;
		made[index].precision = type == DBTYPE_UI4 || type == DBTYPE_I4 ? 10 : type == DBTYPE_UI2 || type == DBTYPE_I2 ? 5 : 0xff;
		made[index].scale = 0xff;
		made[index].flags = DBCOLUMNFLAGS_ISNULLABLE | DBCOLUMNFLAGS_MAYBENULL | (type == DBTYPE_WSTR ? 0 : DBCOLUMNFLAGS_ISFIXEDLENGTH);
	}
	return made;
}

static HRESULT add_rows(rowset *into, statement *from, int which, ULONG count, const VARIANT *restrictions)
{
	const field *const fields = schemas[which].fields;
	WCHAR (*const texts)[LONGEST] = allocate((MOST_COLUMNS + 1) * sizeof *texts);
	HRESULT status = texts ? S_OK : E_OUTOFMEMORY;
	SQLRETURN result = SQL_NO_DATA;
	while (SUCCEEDED(status) && SQL_SUCCEEDED(result = SQLFetch(from->handle))) {
		BOOL there[MOST_COLUMNS + 1] = {0};
		cell cells[MOST_FIELDS];
		LONG sql_type;
		DBTYPE type;
		int index;
		/* Drivers of older versions have fewer columns, and give them only in order. */
		for (index = 1; index <= schemas[which].columns; ++index) {
			SQLLEN length = 0;
			texts[index][0] = 0;
			there[index] = SQL_SUCCEEDED(SQLGetData(from->handle, (SQLUSMALLINT)index, SQL_C_WCHAR, texts[index], sizeof *texts, &length)) &&
				length != SQL_NULL_DATA;
		}
		sql_type = schemas[which].type_at ? number_of(texts[schemas[which].type_at]) : 0;
		type = type_of_sql((SQLSMALLINT)sql_type, schemas[which].unsigned_at && number_of(texts[schemas[which].unsigned_at]) == 1);
		/* The statistics of the table itself are no index, and the columns of a result no parameters. */
		if ((fields == indexes && number_of(texts[7]) == SQL_TABLE_STAT) || (fields == procedure_parameters && number_of(texts[5]) == SQL_RESULT_COL))
			continue;
		for (index = 0; index < schemas[which].count; ++index)
			change_value(fields + index, texts[fields[index].from], fields[index].from && there[fields[index].from], sql_type, type, cells + index);
		if (matches(cells, schemas[which].restricted, count, restrictions))
			status = rowset_append(into, cells);
	}
	if (SUCCEEDED(status) && result != SQL_NO_DATA)
		status = fail(SQL_HANDLE_STMT, from->handle, &IID_IDBSchemaRowset);
	release_memory(texts);
	return status;
}

HRESULT open_schema(session *owner, REFGUID schema, ULONG count, const VARIANT *restrictions, REFIID riid, IUnknown **out)
{
	WCHAR *names[6] = {0};
	statement *from;
	rowset *made = NULL;
	column *own;
	HRESULT status;
	ULONG index;
	int which;
	for (which = 0; which < (int)ARRAYSIZE(schemas) && !IsEqualGUID(schemas[which].id, schema); ++which)
		;
	if (which == ARRAYSIZE(schemas))
		return DB_E_NOTSUPPORTED;
	if (count > schemas[which].restrictions)
		return DB_E_NOTSUPPORTED;
	if (!(own = make_columns(schemas[which].fields, schemas[which].count)))
		return E_OUTOFMEMORY;
	if (FAILED(status = create_rowset(owner, NULL, NULL, own, schemas[which].count, NULL, &made)))
		return status;
	if (FAILED(status = create_statement(owner, &from))) {
		rowset_drop(made);
		return status;
	}
	for (index = 0; index < count; ++index)
		if (V_VT(restrictions + index) == VT_BSTR && V_BSTR(restrictions + index))
			names[index] = V_BSTR(restrictions + index);
	status = SQL_SUCCEEDED(ask(from->handle, schema, names)) ? add_rows(made, from, which, count, restrictions) :
		fail(SQL_HANDLE_STMT, from->handle, &IID_IDBSchemaRowset);
	statement_drop(from);
	if (SUCCEEDED(status))
		status = rowset_query(made, riid, (void **)out);
	rowset_drop(made);
	return status;
}
