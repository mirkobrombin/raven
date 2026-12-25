/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msdasql component: the data source, a connection of ODBC with its properties and what the driver says about itself. */
#include "provider.h"

HRESULT source_query(source *self, REFIID riid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IDBInitialize) ? (void *)&self->starter :
		IsEqualGUID(riid, &IID_IDBProperties) ? (void *)&self->properties : IsEqualGUID(riid, &IID_IPersist) ? (void *)&self->persist :
		IsEqualGUID(riid, &IID_ISupportErrorInfo) ? (void *)&self->support : NULL;
	if (!*out && (IsEqualGUID(riid, &IID_IDBCreateSession) || IsEqualGUID(riid, &IID_IDBInfo))) {
		if (!self->connected)
			return E_UNEXPECTED;
		*out = IsEqualGUID(riid, &IID_IDBInfo) ? (void *)&self->literals : (void *)&self->sessions;
	}
	if (!*out)
		return E_NOINTERFACE;
	source_add(self);
	return S_OK;
}

ULONG source_add(source *self) { return InterlockedIncrement(&self->references); }

static void hang_up(source *self)
{
	if (self->connected)
		SQLDisconnect(self->connection);
	self->connected = FALSE;
	if (self->connection)
		SQLFreeHandle(SQL_HANDLE_DBC, self->connection);
	if (self->environment)
		SQLFreeHandle(SQL_HANDLE_ENV, self->environment);
	self->connection = NULL;
	self->environment = NULL;
}

ULONG source_drop(source *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		hang_up(self);
		bag_end(&self->values);
		release_memory(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

FACE(source, starter, IDBInitialize)
FACE(source, properties, IDBProperties)
FACE(source, sessions, IDBCreateSession)
FACE(source, literals, IDBInfo)
FACE(source, persist, IPersist)

/* Whether a connection string of ODBC assigns a name, "DSN=" for example. */
static BOOL assigns(const WCHAR *text, const WCHAR *name)
{
	const int length = lstrlenW(name);
	BOOL braces = FALSE;
	while (*text) {
		while (*text == ' ' || *text == ';')
			++text;
		if (CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, text, min(length, lstrlenW(text)), name, length) == CSTR_EQUAL) {
			const WCHAR *after = text + length;
			while (*after == ' ')
				++after;
			if (*after == '=')
				return TRUE;
		}
		for (; *text && (*text != ';' || braces); ++text)
			braces = *text == '{' ? TRUE : *text == '}' ? FALSE : braces;
	}
	return FALSE;
}

static void add_part(WCHAR *out, const WCHAR *name, const WCHAR *value)
{
	const int length = lstrlenW(out);
	if (!value)
		return;
	if (length && out[length - 1] != ';')
		lstrcatW(out, L";");
	lstrcatW(out, name);
	lstrcatW(out, L"=");
	lstrcatW(out, value);
}

static WCHAR *build_string(const bag *values)
{
	const WCHAR *const given = bag_text(values, &DBPROPSET_DBINIT, DBPROP_INIT_PROVIDERSTRING);
	const WCHAR *const name = bag_text(values, &DBPROPSET_DBINIT, DBPROP_INIT_DATASOURCE);
	const WCHAR *const user = bag_text(values, &DBPROPSET_DBINIT, DBPROP_AUTH_USERID);
	const WCHAR *const password = bag_text(values, &DBPROPSET_DBINIT, DBPROP_AUTH_PASSWORD);
	const WCHAR *const catalog = bag_text(values, &DBPROPSET_DBINIT, DBPROP_INIT_CATALOG);
	const WCHAR *const all[] = {given, name, user, password, catalog};
	size_t letters = 64;
	WCHAR *made;
	int index;
	for (index = 0; index < (int)ARRAYSIZE(all); ++index)
		letters += all[index] ? lstrlenW(all[index]) : 0;
	if (!(made = allocate(letters * sizeof(WCHAR))))
		return NULL;
	/* The driver reads the first assignment of a name, and which source it is comes before all else. */
	if (name && !(given && (assigns(given, L"DSN") || assigns(given, L"DRIVER") || assigns(given, L"FILEDSN"))))
		add_part(made, L"DSN", name);
	if (given) {
		if (*made)
			lstrcatW(made, L";");
		lstrcatW(made, given);
	}
	if (!given || !assigns(given, L"UID"))
		add_part(made, L"UID", user);
	if (!given || !assigns(given, L"PWD"))
		add_part(made, L"PWD", password);
	if (!given || !assigns(given, L"DATABASE"))
		add_part(made, L"DATABASE", catalog);
	return made;
}

static HRESULT WINAPI starter_Initialize(IDBInitialize *face)
{
	source *const self = CONTAINING_RECORD(face, source, starter);
	const VARIANT *const window = bag_find(&self->values, &DBPROPSET_DBINIT, DBPROP_INIT_HWND);
	const LONG prompt = bag_number(&self->values, &DBPROPSET_DBINIT, DBPROP_INIT_PROMPT, DBPROMPT_NOPROMPT);
	const LONG time = bag_number(&self->values, &DBPROPSET_DBINIT, DBPROP_INIT_TIMEOUT, 0);
	const LONG mode = bag_number(&self->values, &DBPROPSET_DBINIT, DBPROP_INIT_MODE, 0);
	HWND parent = V_VT(window) == VT_I8 ? (HWND)(LONG_PTR)V_I8(window) : V_VT(window) == VT_I4 ? (HWND)(LONG_PTR)V_I4(window) : NULL;
	SQLWCHAR *whole;
	WCHAR *wanted;
	SQLSMALLINT length = 0;
	SQLRETURN result;
	HRESULT status;
	if (self->connected)
		return DB_E_ALREADYINITIALIZED;
	if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &self->environment)))
		return E_OUTOFMEMORY;
	SQLSetEnvAttr(self->environment, SQL_ATTR_ODBC_VERSION, (SQLPOINTER)SQL_OV_ODBC3, 0);
	if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_DBC, self->environment, &self->connection))) {
		hang_up(self);
		return E_OUTOFMEMORY;
	}
	if (time > 0)
		SQLSetConnectAttrW(self->connection, SQL_ATTR_LOGIN_TIMEOUT, (SQLPOINTER)(ULONG_PTR)time, 0);
	if ((mode & DB_MODE_READWRITE) == DB_MODE_READ)
		SQLSetConnectAttrW(self->connection, SQL_ATTR_ACCESS_MODE, (SQLPOINTER)SQL_MODE_READ_ONLY, 0);
	wanted = build_string(&self->values);
	whole = allocate(4096 * sizeof *whole);
	if (!wanted || !whole) {
		release_memory(wanted);
		release_memory(whole);
		hang_up(self);
		return E_OUTOFMEMORY;
	}
	if (!parent && prompt != DBPROMPT_NOPROMPT)
		parent = GetDesktopWindow();
	result = SQLDriverConnectW(self->connection, parent, wanted, SQL_NTS, whole, 4096, &length, prompt == DBPROMPT_PROMPT ? SQL_DRIVER_PROMPT :
		prompt == DBPROMPT_COMPLETE ? SQL_DRIVER_COMPLETE : prompt == DBPROMPT_COMPLETEREQUIRED ? SQL_DRIVER_COMPLETE_REQUIRED : SQL_DRIVER_NOPROMPT);
	if (SQL_SUCCEEDED(result)) {
		VARIANT *const kept = bag_find(&self->values, &DBPROPSET_DBINIT, DBPROP_INIT_PROVIDERSTRING);
		/* From now on the properties say what the driver made of them. */
		if (*whole) {
			VariantClear(kept);
			V_VT(kept) = VT_BSTR;
			V_BSTR(kept) = SysAllocString(whole);
		}
		self->connected = TRUE;
		status = S_OK;
	} else {
		status = result == SQL_NO_DATA ? DB_E_CANCELED : fail(SQL_HANDLE_DBC, self->connection, &IID_IDBInitialize);
		hang_up(self);
	}
	release_memory(wanted);
	release_memory(whole);
	return status;
}

static HRESULT WINAPI starter_Uninitialize(IDBInitialize *face)
{
	source *const self = CONTAINING_RECORD(face, source, starter);
	hang_up(self);
	return S_OK;
}

static IDBInitializeVtbl starter_methods = {starter_QueryInterface, starter_AddRef, starter_Release, starter_Initialize, starter_Uninitialize};

/* what the driver says about itself */

static LONG translate_case(SQLUINTEGER value)
{
	return value == SQL_IC_UPPER ? DBPROPVAL_IC_UPPER : value == SQL_IC_LOWER ? DBPROPVAL_IC_LOWER : value == SQL_IC_SENSITIVE ? DBPROPVAL_IC_SENSITIVE :
		DBPROPVAL_IC_MIXED;
}

static LONG translate_number(DBPROPID id, SQLUINTEGER value)
{
	switch (id) {
	case DBPROP_IDENTIFIERCASE: case DBPROP_QUOTEDIDENTIFIERCASE:
		return translate_case(value);
	case DBPROP_SUPPORTEDTXNDDL:
		return value == SQL_TC_DML ? DBPROPVAL_TC_DML : value == SQL_TC_DDL_COMMIT ? DBPROPVAL_TC_DDL_COMMIT : value == SQL_TC_DDL_IGNORE ?
			DBPROPVAL_TC_DDL_IGNORE : value == SQL_TC_ALL ? DBPROPVAL_TC_ALL : DBPROPVAL_TC_NONE;
	case DBPROP_SUPPORTEDTXNISOLEVELS:
		return (value & SQL_TXN_READ_UNCOMMITTED ? DBPROPVAL_TI_READUNCOMMITTED : 0) | (value & SQL_TXN_READ_COMMITTED ? DBPROPVAL_TI_READCOMMITTED : 0) |
			(value & SQL_TXN_REPEATABLE_READ ? DBPROPVAL_TI_REPEATABLEREAD : 0) | (value & SQL_TXN_SERIALIZABLE ? DBPROPVAL_TI_SERIALIZABLE : 0);
	case DBPROP_CONCATNULLBEHAVIOR:
		return value == SQL_CB_NULL ? DBPROPVAL_CB_NULL : DBPROPVAL_CB_NON_NULL;
	case DBPROP_NULLCOLLATION:
		return value == SQL_NC_HIGH ? DBPROPVAL_NC_HIGH : value == SQL_NC_LOW ? DBPROPVAL_NC_LOW : value == SQL_NC_START ? DBPROPVAL_NC_START :
			DBPROPVAL_NC_END;
	case DBPROP_GROUPBY:
		return value <= SQL_GB_NO_RELATION ? 1 << value : DBPROPVAL_GB_COLLATE;
	case DBPROP_CATALOGLOCATION:
		return value == SQL_CL_END ? 2 : 1;
	}
	return (LONG)value;
}

static BOOL read_driver(void *owner, const property *which, VARIANT *out)
{
	static const struct {
		DBPROPID id;
		SQLUSMALLINT info;
		BOOL small;
	} infos[] = {
		{DBPROP_DATASOURCENAME, SQL_DATA_SOURCE_NAME, FALSE}, {DBPROP_DBMSNAME, SQL_DBMS_NAME, FALSE}, {DBPROP_DBMSVER, SQL_DBMS_VER, FALSE},
		{DBPROP_SERVERNAME, SQL_SERVER_NAME, FALSE}, {DBPROP_USERNAME, SQL_USER_NAME, FALSE}, {DBPROP_CATALOGTERM, SQL_CATALOG_TERM, FALSE},
		{DBPROP_SCHEMATERM, SQL_SCHEMA_TERM, FALSE}, {DBPROP_TABLETERM, SQL_TABLE_TERM, FALSE}, {DBPROP_PROCEDURETERM, SQL_PROCEDURE_TERM, FALSE},
		{DBPROP_DATASOURCEREADONLY, SQL_DATA_SOURCE_READ_ONLY, FALSE}, {DBPROP_ORDERBYCOLUMNSINSELECT, SQL_ORDER_BY_COLUMNS_IN_SELECT, FALSE},
		{DBPROP_ACTIVESESSIONS, SQL_MAX_DRIVER_CONNECTIONS, TRUE}, {DBPROP_IDENTIFIERCASE, SQL_IDENTIFIER_CASE, TRUE},
		{DBPROP_QUOTEDIDENTIFIERCASE, SQL_QUOTED_IDENTIFIER_CASE, TRUE}, {DBPROP_SUPPORTEDTXNDDL, SQL_TXN_CAPABLE, TRUE},
		{DBPROP_SUPPORTEDTXNISOLEVELS, SQL_TXN_ISOLATION_OPTION, FALSE}, {DBPROP_CONCATNULLBEHAVIOR, SQL_CONCAT_NULL_BEHAVIOR, TRUE},
		{DBPROP_NULLCOLLATION, SQL_NULL_COLLATION, TRUE}, {DBPROP_GROUPBY, SQL_GROUP_BY, TRUE}, {DBPROP_MAXROWSIZE, SQL_MAX_ROW_SIZE, FALSE},
		{DBPROP_MAXTABLESINSELECT, SQL_MAX_TABLES_IN_SELECT, TRUE}, {DBPROP_CATALOGLOCATION, SQL_CATALOG_LOCATION, TRUE},
		{DBPROP_CATALOGUSAGE, SQL_CATALOG_USAGE, FALSE}, {DBPROP_SCHEMAUSAGE, SQL_SCHEMA_USAGE, FALSE}, {DBPROP_SUBQUERIES, SQL_SUBQUERIES, FALSE},
	};
	source *const self = owner;
	SQLWCHAR text[256] = {0};
	SQLSMALLINT length;
	int index;
	if (!self->connected)
		return FALSE;
	if (which->id == DBPROP_CURRENTCATALOG) {
		SQLINTEGER bytes = 0;
		if (!SQL_SUCCEEDED(SQLGetConnectAttrW(self->connection, SQL_ATTR_CURRENT_CATALOG, text, sizeof text, &bytes)))
			return FALSE;
		V_VT(out) = VT_BSTR;
		V_BSTR(out) = SysAllocString(text);
		return TRUE;
	}
	for (index = 0; index < (int)ARRAYSIZE(infos); ++index) {
		SQLUINTEGER value = 0;
		if (infos[index].id != which->id || !IsEqualGUID(which->set, &DBPROPSET_DATASOURCEINFO))
			continue;
		if (which->type == VT_I4) {
			if (!SQL_SUCCEEDED(SQLGetInfoW(self->connection, infos[index].info, &value, sizeof value, &length)))
				return FALSE;
			V_VT(out) = VT_I4;
			V_I4(out) = translate_number(which->id, infos[index].small ? value & 0xffff : value);
			return TRUE;
		}
		if (!SQL_SUCCEEDED(SQLGetInfoW(self->connection, infos[index].info, text, sizeof text, &length)))
			return FALSE;
		V_VT(out) = which->type;
		if (which->type == VT_BOOL)
			V_BOOL(out) = *text == 'Y' ? VARIANT_TRUE : VARIANT_FALSE;
		else
			V_BSTR(out) = SysAllocString(text);
		return TRUE;
	}
	return FALSE;
}

/* Before there is a connection only its own properties are there. */
static const DBPROPIDSET first_set = {NULL, 0, {0xc8b522bc, 0x5cf3, 0x11ce, {0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d}}};

static HRESULT WINAPI properties_GetProperties(IDBProperties *face, ULONG count, const DBPROPIDSET *sets, ULONG *out_count, DBPROPSET **out)
{
	source *const self = CONTAINING_RECORD(face, source, properties);
	const BOOL early = !count && !self->connected;
	return bag_get(&self->values, early ? 1 : count, early ? &first_set : sets, out_count, out, read_driver, self);
}

static HRESULT WINAPI properties_GetPropertyInfo(IDBProperties *face, ULONG count, const DBPROPIDSET *sets, ULONG *out_count, DBPROPINFOSET **out,
	OLECHAR **texts)
{
	source *const self = CONTAINING_RECORD(face, source, properties);
	const BOOL early = !count && !self->connected;
	return bag_info(&self->values, early ? 1 : count, early ? &first_set : sets, out_count, out, texts);
}

static HRESULT WINAPI properties_SetProperties(IDBProperties *face, ULONG count, DBPROPSET *sets)
{
	source *const self = CONTAINING_RECORD(face, source, properties);
	HRESULT status;
	ULONG set, index;
	/* The connection is made with what was set before. */
	for (set = 0; self->connected && set < count; ++set)
		if (IsEqualGUID(&sets[set].guidPropertySet, &DBPROPSET_DBINIT)) {
			for (index = 0; index < sets[set].cProperties; ++index)
				sets[set].rgProperties[index].dwStatus = DBPROPSTATUS_NOTSETTABLE;
			return DB_E_ALREADYINITIALIZED;
		}
	status = bag_set(&self->values, count, sets);
	if (self->connected && SUCCEEDED(status)) {
		const WCHAR *const catalog = bag_text(&self->values, &DBPROPSET_DATASOURCE, DBPROP_CURRENTCATALOG);
		if (catalog && !SQL_SUCCEEDED(SQLSetConnectAttrW(self->connection, SQL_ATTR_CURRENT_CATALOG, (SQLPOINTER)catalog, SQL_NTS)))
			return fail(SQL_HANDLE_DBC, self->connection, &IID_IDBProperties);
	}
	return status;
}

static IDBPropertiesVtbl properties_methods = {properties_QueryInterface, properties_AddRef, properties_Release, properties_GetProperties,
	properties_GetPropertyInfo, properties_SetProperties};

static HRESULT WINAPI sessions_CreateSession(IDBCreateSession *face, IUnknown *outer, REFIID riid, IUnknown **out)
{
	source *const self = CONTAINING_RECORD(face, source, sessions);
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return outer ? DB_E_NOAGGREGATION : self->connected ? create_session(self, riid, out) : E_UNEXPECTED;
}

static IDBCreateSessionVtbl sessions_methods = {sessions_QueryInterface, sessions_AddRef, sessions_Release, sessions_CreateSession};

static HRESULT WINAPI literals_GetKeywords(IDBInfo *face, LPOLESTR *out)
{
	source *const self = CONTAINING_RECORD(face, source, literals);
	SQLSMALLINT length = 0;
	if (!out)
		return E_INVALIDARG;
	if (!(*out = CoTaskMemAlloc(8192 * sizeof(WCHAR))))
		return E_OUTOFMEMORY;
	**out = 0;
	SQLGetInfoW(self->connection, SQL_KEYWORDS, *out, 8192 * sizeof(WCHAR), &length);
	return S_OK;
}
