/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: the Connection. */
#include "ado.h"
#include <msdasc.h>

static const CLSID initializer_class = {0x2206cdb0, 0x19c1, 0x11d1, {0x89, 0xe0, 0x00, 0xc0, 0x4f, 0xd7, 0xa8, 0x29}};
static const IID initializer_iid = {0x2206ccb1, 0x19c1, 0x11d1, {0x89, 0xe0, 0x00, 0xc0, 0x4f, 0xd7, 0xa8, 0x29}};

BOOL connection_is_open(const connection *self) { return self->session != NULL; }

static void hang_up(connection *self)
{
	if (self->session)
		IUnknown_Release(self->session);
	if (self->source) {
		IDBInitialize_Uninitialize(self->source);
		IDBInitialize_Release(self->source);
	}
	self->session = NULL;
	self->source = NULL;
	self->level = 0;
}

static void connection_end(object *base)
{
	connection *const self = (connection *)base;
	collection_clear(&self->properties);
	hang_up(self);
	collection_clear(&self->errors);
	sinks_end(&self->listeners);
	release_memory(self->text);
	release_memory(self->provider);
	release_memory(self->database);
	release_memory(self);
}

static HRESULT connection_more(object *base, REFIID riid, void **out)
{
	connection *const self = (connection *)base;
	*out = IsEqualGUID(riid, &IID_ADOConnectionConstruction15) || IsEqualGUID(riid, &IID_ADOConnectionConstruction) ? (void *)&self->construction :
		IsEqualGUID(riid, &IID_IConnectionPointContainer) ? (void *)&self->points : NULL;
	return S_OK;
}

static const kind connection_kind = {"Connection", {&IID__Connection, &IID_Connection15, &IID__ADO}, connection_end, connection_more, -1};

static HRESULT set_text(WCHAR **into, const WCHAR *text)
{
	WCHAR *const made = copy_text(text ? text : L"");
	if (!made)
		return E_OUTOFMEMORY;
	release_memory(*into);
	*into = made;
	return S_OK;
}

static HRESULT give_text(const WCHAR *text, BSTR *out) { return !out ? E_POINTER : (*out = text_of(text)) ? S_OK : E_OUTOFMEMORY; }

static HRESULT give_number(LONG number, LONG *out)
{
	if (!out)
		return E_POINTER;
	*out = number;
	return S_OK;
}

static HRESULT WINAPI connection_get_Properties(_ADOConnection *face, ADOProperties **out)
{
	connection *const self = (connection *)face;
	if (!out)
		return E_POINTER;
	object_add(&self->properties);
	*out = (ADOProperties *)&self->properties;
	return S_OK;
}

static HRESULT WINAPI connection_get_ConnectionString(_ADOConnection *face, BSTR *out)
{
	const connection *const self = (connection *)face;
	IDataInitialize *maker;
	WCHAR *text = NULL;
	if (!out)
		return E_POINTER;
	if (self->source && SUCCEEDED(CoCreateInstance(&initializer_class, NULL, CLSCTX_INPROC_SERVER, &initializer_iid, (void **)&maker))) {
		IDataInitialize_GetInitializationString(maker, (IUnknown *)self->source, FALSE, &text);
		IDataInitialize_Release(maker);
	}
	*out = text_of(text ? text : self->text);
	CoTaskMemFree(text);
	return *out ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI connection_put_ConnectionString(_ADOConnection *face, BSTR text)
{
	connection *const self = (connection *)face;
	return self->session ? fail(adErrObjectOpen) : set_text(&self->text, text);
}

static HRESULT WINAPI connection_get_CommandTimeout(_ADOConnection *face, LONG *out) { return give_number(((connection *)face)->timeout, out); }

static HRESULT WINAPI connection_put_CommandTimeout(_ADOConnection *face, LONG seconds)
{
	if (seconds < 0)
		return fail(adErrInvalidArgument);
	((connection *)face)->timeout = seconds;
	return S_OK;
}

static HRESULT WINAPI connection_get_ConnectionTimeout(_ADOConnection *face, LONG *out) { return give_number(((connection *)face)->connect_timeout, out); }

static HRESULT WINAPI connection_put_ConnectionTimeout(_ADOConnection *face, LONG seconds)
{
	connection *const self = (connection *)face;
	if (self->session)
		return fail(adErrObjectOpen);
	if (seconds < 0)
		return fail(adErrInvalidArgument);
	self->connect_timeout = seconds;
	return S_OK;
}

static HRESULT WINAPI connection_get_Version(_ADOConnection *face, BSTR *out) { return give_text(L"6.1", out); }

static HRESULT WINAPI connection_Close(_ADOConnection *face)
{
	connection *const self = (connection *)face;
	if (!self->session)
		return fail(adErrObjectClosed);
	if (self->level)
		return fail(adErrInTransaction);
	collection_clear(&self->properties);
	hang_up(self);
	connection_event(self, 8, 0, S_OK, NULL, NULL);
	return S_OK;
}

static HRESULT WINAPI connection_Execute(_ADOConnection *face, BSTR text, VARIANT *affected, long options, _ADORecordset **out)
{
	connection *const self = (connection *)face;
	request what = {NULL, NULL, 0, self->timeout, 0, FALSE, (options != -1 && options & adExecuteNoRecords) || !out, NULL, NULL};
	recordset *made = NULL;
	execution *from = NULL;
	IUnknown *rows = NULL;
	LONG count = -1;
	HRESULT status;
	WCHAR *words;
	BSTR given;
	if (out)
		*out = NULL;
	if (!self->session)
		return fail(adErrObjectClosed);
	given = text_of(text);
	if (!will_execute(self, &given, &options, NULL)) {
		SysFreeString(given);
		return fail(adErrOperationCancelled);
	}
	words = statement_text(given ? given : L"", options, FALSE, FALSE, 0);
	SysFreeString(given);
	if (!words)
		return E_OUTOFMEMORY;
	what.text = words;
	collection_clear(&self->errors);
	status = run_request(self, &what, &count, &rows, &from);
	release_memory(words);
	if (SUCCEEDED(status) && affected) {
		VariantClear(affected);
		V_VT(affected) = VT_I4;
		V_I4(affected) = count;
	}
	/* Without rows the recordset that comes back is a closed one. */
	if (SUCCEEDED(status) && out && SUCCEEDED(status = recordset_new(self, &made))) {
		made->source = copy_text(text);
		status = recordset_take(made, rows, from);
		if (SUCCEEDED(status)) {
			made->lock = adLockReadOnly;
			*out = (_ADORecordset *)made;
		} else {
			object_drop(made);
			made = NULL;
		}
	}
	if (rows)
		IUnknown_Release(rows);
	execution_drop(from);
	connection_event(self, 5, count, status, NULL, made);
	return status;
}

static ITransactionLocal *transaction_of(const connection *self)
{
	ITransactionLocal *out;
	return self->session && SUCCEEDED(IUnknown_QueryInterface(self->session, &IID_ITransactionLocal, (void **)&out)) ? out : NULL;
}

static HRESULT begin(connection *self)
{
	ITransactionLocal *const with = transaction_of(self);
	HRESULT status;
	ULONG level = 0;
	if (!with)
		return fail(self->session ? adErrFeatureNotAvailable : adErrObjectClosed);
	status = ITransactionLocal_StartTransaction(with, self->isolation == adXactUnspecified ? (ISOLEVEL)ISOLATIONLEVEL_READCOMMITTED : (ISOLEVEL)self->isolation, 0, NULL, &level);
	ITransactionLocal_Release(with);
	if (FAILED(status))
		return provider_failed(self, status);
	++self->level;
	return S_OK;
}

static HRESULT WINAPI connection_BeginTrans(_ADOConnection *face, long *level)
{
	connection *const self = (connection *)face;
	const HRESULT status = begin(self);
	if (level)
		*level = self->level;
	if (self->session)
		connection_event(self, 1, self->level, status, NULL, NULL);
	return status;
}

static HRESULT finish(connection *self, BOOL commit)
{
	ITransactionLocal *const with = transaction_of(self);
	HRESULT status;
	if (!with)
		return fail(self->session ? adErrFeatureNotAvailable : adErrObjectClosed);
	if (!self->level) {
		ITransactionLocal_Release(with);
		return fail(adErrInvalidTransaction);
	}
	status = commit ? ITransactionLocal_Commit(with, FALSE, XACTTC_SYNC, 0) : ITransactionLocal_Abort(with, NULL, FALSE, FALSE);
	ITransactionLocal_Release(with);
	if (SUCCEEDED(status))
		--self->level;
	else
		provider_failed(self, status);
	connection_event(self, commit ? 3 : 2, 0, status, NULL, NULL);
	/* The next transaction begins at once if the attributes say so. */
	if (SUCCEEDED(status) && self->attributes & (commit ? adXactCommitRetaining : adXactAbortRetaining))
		return begin(self);
	return status;
}

static HRESULT WINAPI connection_CommitTrans(_ADOConnection *face) { return finish((connection *)face, TRUE); }

static HRESULT WINAPI connection_RollbackTrans(_ADOConnection *face) { return finish((connection *)face, FALSE); }

/* The string with what is said outside of it, which the string wins over: the provider, the user and what properties were set. */
static WCHAR *whole_text(const connection *self, const WCHAR *text, const WCHAR *user, const WCHAR *password)
{
	const struct {
		const WCHAR *name, *value;
	} more[] = {{L"Provider=", self->provider}, {L"User ID=", user}, {L"Password=", password}};
	size_t length = lstrlenW(text) + 1;
	WCHAR *made, *at;
	int index;
	for (index = 0; index < (int)ARRAYSIZE(more); ++index)
		length += more[index].value ? lstrlenW(more[index].name) + 2 * lstrlenW(more[index].value) + 4 : 0;
	if (!(made = at = allocate(length * sizeof(WCHAR))))
		return NULL;
	for (index = 0; index < (int)ARRAYSIZE(more); ++index) {
		const WCHAR *from = more[index].value;
		BOOL named = FALSE;
		/* A string that names its provider keeps it. */
		if (!index && from) {
			const WCHAR *each;
			for (each = text; *each && !named; ++each)
				named = CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, each, min(9, lstrlenW(each)), L"Provider=", 9) == CSTR_EQUAL;
		}
		if (!from || !*from || named)
			continue;
		at += lstrlenW(lstrcpyW(at, more[index].name));
		*at++ = '"';
		for (; *from; ++from) {
			if (*from == '"')
				*at++ = '"';
			*at++ = *from;
		}
		*at++ = '"';
		*at++ = ';';
	}
	lstrcpyW(at, text);
	return made;
}

static void set_property(IDBInitialize *source, const GUID *group, DBPROPID id, VARTYPE type, LONG number, const WCHAR *text)
{
	DBPROP one = {id, DBPROPOPTIONS_OPTIONAL};
	DBPROPSET set = {&one, 1, *group};
	IDBProperties *properties;
	if (FAILED(IDBInitialize_QueryInterface(source, &IID_IDBProperties, (void **)&properties)))
		return;
	V_VT(&one.vValue) = type;
	if (type == VT_BSTR)
		V_BSTR(&one.vValue) = SysAllocString(text);
	else
		V_I4(&one.vValue) = number;
	IDBProperties_SetProperties(properties, 1, &set);
	VariantClear(&one.vValue);
	IDBProperties_Release(properties);
}

static HRESULT open_source(connection *self, const WCHAR *text)
{
	IDBCreateSession *maker;
	IDataInitialize *initializer;
	HRESULT status = CoCreateInstance(&initializer_class, NULL, CLSCTX_INPROC_SERVER, &initializer_iid, (void **)&initializer);
	if (FAILED(status))
		return fail(adErrProviderNotFound);
	status = IDataInitialize_GetDataSource(initializer, NULL, CLSCTX_INPROC_SERVER, text, &IID_IDBInitialize, (IUnknown **)&self->source);
	IDataInitialize_Release(initializer);
	if (FAILED(status))
		return status == REGDB_E_CLASSNOTREG || status == DB_E_ERRORSINCOMMAND ? fail(adErrProviderNotFound) : provider_failed(self, status);
	set_property(self->source, &DBPROPSET_DBINIT, DBPROP_INIT_TIMEOUT, VT_I4, self->connect_timeout, NULL);
	if (self->mode)
		set_property(self->source, &DBPROPSET_DBINIT, DBPROP_INIT_MODE, VT_I4, self->mode, NULL);
	properties_apply(&self->properties, (IUnknown *)self->source);
	SetErrorInfo(0, NULL);
	if (FAILED(status = IDBInitialize_Initialize(self->source)))
		return provider_failed(self, status);
	if (status != S_OK) {
		provider_failed(self, status);
		connection_event(self, 0, 0, S_OK, NULL, NULL);
	}
	if (FAILED(status = IDBInitialize_QueryInterface(self->source, &IID_IDBCreateSession, (void **)&maker)))
		return status;
	status = IDBCreateSession_CreateSession(maker, NULL, &IID_IUnknown, &self->session);
	IDBCreateSession_Release(maker);
	return FAILED(status) ? provider_failed(self, status) : S_OK;
}

HRESULT connection_open(connection *self, const WCHAR *text, const WCHAR *user, const WCHAR *password)
{
	IDBProperties *describer;
	BSTR given, name, secret;
	HRESULT status;
	WCHAR *whole;
	if (self->session)
		return fail(adErrObjectOpen);
	if (text && *text && FAILED(status = set_text(&self->text, text)))
		return status;
	collection_clear(&self->errors);
	given = text_of(self->text);
	name = text_of(user);
	secret = text_of(password);
	status = will_connect(self, &given, &name, &secret) ? S_OK : fail(adErrOperationCancelled);
	whole = SUCCEEDED(status) ? whole_text(self, given ? given : L"", name, secret) : NULL;
	SysFreeString(given);
	SysFreeString(name);
	SysFreeString(secret);
	if (!whole)
		return FAILED(status) ? status : E_OUTOFMEMORY;
	status = open_source(self, whole);
	SecureZeroMemory(whole, lstrlenW(whole) * sizeof(WCHAR));
	release_memory(whole);
	if (FAILED(status)) {
		IErrorInfo *said = NULL;
		GetErrorInfo(0, &said);
		hang_up(self);
		SetErrorInfo(0, said);
		if (said)
			IErrorInfo_Release(said);
	} else {
		if (self->database && *self->database)
			set_property(self->source, &DBPROPSET_DATASOURCE, DBPROP_CURRENTCATALOG, VT_BSTR, 0, self->database);
		collection_clear(&self->properties);
		if (SUCCEEDED(IDBInitialize_QueryInterface(self->source, &IID_IDBProperties, (void **)&describer))) {
			const DBPROPIDSET sets[] = {{NULL, 0, DBPROPSET_DBINITALL}, {NULL, 0, DBPROPSET_DATASOURCEALL}, {NULL, 0, DBPROPSET_DATASOURCEINFOALL}};
			properties_fill(&self->properties, describer, (IUnknown *)describer, sets, ARRAYSIZE(sets));
			IDBProperties_Release(describer);
		}
	}
	connection_event(self, 7, 0, status, NULL, NULL);
	return status;
}

static HRESULT WINAPI connection_Open(_ADOConnection *face, BSTR text, BSTR user, BSTR password, long options)
{
	return connection_open((connection *)face, text, user, password);
}

static HRESULT WINAPI connection_get_Errors(_ADOConnection *face, ADOErrors **out)
{
	connection *const self = (connection *)face;
	if (!out)
		return E_POINTER;
	object_add(&self->errors);
	*out = (ADOErrors *)&self->errors;
	return S_OK;
}

static HRESULT WINAPI connection_get_DefaultDatabase(_ADOConnection *face, BSTR *out)
{
	connection *const self = (connection *)face;
	DBPROPID id = DBPROP_CURRENTCATALOG;
	const DBPROPIDSET wanted = {&id, 1, DBPROPSET_DATASOURCE};
	IDBProperties *properties;
	DBPROPSET *sets = NULL;
	ULONG count = 0;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (self->source && SUCCEEDED(IDBInitialize_QueryInterface(self->source, &IID_IDBProperties, (void **)&properties))) {
		IDBProperties_GetProperties(properties, 1, &wanted, &count, &sets);
		IDBProperties_Release(properties);
		if (count && sets->cProperties) {
			if (V_VT(&sets->rgProperties->vValue) == VT_BSTR)
				*out = text_of(V_BSTR(&sets->rgProperties->vValue));
			VariantClear(&sets->rgProperties->vValue);
			CoTaskMemFree(sets->rgProperties);
		}
		CoTaskMemFree(sets);
	}
	return *out ? S_OK : give_text(self->database, out);
}

static HRESULT WINAPI connection_put_DefaultDatabase(_ADOConnection *face, BSTR name)
{
	connection *const self = (connection *)face;
	const HRESULT status = set_text(&self->database, name);
	if (SUCCEEDED(status) && self->source)
		set_property(self->source, &DBPROPSET_DATASOURCE, DBPROP_CURRENTCATALOG, VT_BSTR, 0, self->database);
	return status;
}

static HRESULT WINAPI connection_get_IsolationLevel(_ADOConnection *face, IsolationLevelEnum *out)
{
	return give_number(((connection *)face)->isolation, (LONG *)out);
}

static HRESULT WINAPI connection_put_IsolationLevel(_ADOConnection *face, IsolationLevelEnum level)
{
	((connection *)face)->isolation = level;
	return S_OK;
}

static HRESULT WINAPI connection_get_Attributes(_ADOConnection *face, long *out) { return give_number(((connection *)face)->attributes, out); }

static HRESULT WINAPI connection_put_Attributes(_ADOConnection *face, long attributes)
{
	if (attributes & ~(adXactCommitRetaining | adXactAbortRetaining))
		return fail(adErrInvalidArgument);
	((connection *)face)->attributes = attributes;
	return S_OK;
}

static HRESULT WINAPI connection_get_CursorLocation(_ADOConnection *face, CursorLocationEnum *out)
{
	return give_number(((connection *)face)->location, (LONG *)out);
}

static HRESULT WINAPI connection_put_CursorLocation(_ADOConnection *face, CursorLocationEnum location)
{
	if (location < adUseNone || location > adUseClient)
		return fail(adErrInvalidArgument);
	((connection *)face)->location = location;
	return S_OK;
}

static HRESULT WINAPI connection_get_Mode(_ADOConnection *face, ConnectModeEnum *out) { return give_number(((connection *)face)->mode, (LONG *)out); }

static HRESULT WINAPI connection_put_Mode(_ADOConnection *face, ConnectModeEnum mode)
{
	connection *const self = (connection *)face;
	if (self->session)
		return fail(adErrObjectOpen);
	self->mode = mode;
	return S_OK;
}

static HRESULT WINAPI connection_get_Provider(_ADOConnection *face, BSTR *out)
{
	const connection *const self = (connection *)face;
	return give_text(self->provider ? self->provider : L"MSDASQL", out);
}

static HRESULT WINAPI connection_put_Provider(_ADOConnection *face, BSTR name)
{
	connection *const self = (connection *)face;
	return self->session ? fail(adErrObjectOpen) : set_text(&self->provider, name);
}

static HRESULT WINAPI connection_get_State(_ADOConnection *face, LONG *out)
{
	return give_number(((connection *)face)->session ? adStateOpen : adStateClosed, out);
}

static HRESULT WINAPI connection_OpenSchema(_ADOConnection *face, SchemaEnum schema, VARIANT restrictions, VARIANT id, _ADORecordset **out)
{
	const struct {
		LONG schema;
		const GUID *id;
	} schemas[] = {
		{adSchemaAsserts, &DBSCHEMA_ASSERTIONS}, {adSchemaCatalogs, &DBSCHEMA_CATALOGS}, {adSchemaCharacterSets, &DBSCHEMA_CHARACTER_SETS},
		{adSchemaCollations, &DBSCHEMA_COLLATIONS}, {adSchemaColumns, &DBSCHEMA_COLUMNS}, {adSchemaCheckConstraints, &DBSCHEMA_CHECK_CONSTRAINTS},
		{adSchemaConstraintColumnUsage, &DBSCHEMA_CONSTRAINT_COLUMN_USAGE}, {adSchemaConstraintTableUsage, &DBSCHEMA_CONSTRAINT_TABLE_USAGE},
		{adSchemaKeyColumnUsage, &DBSCHEMA_KEY_COLUMN_USAGE}, {adSchemaReferentialConstraints, &DBSCHEMA_REFERENTIAL_CONSTRAINTS},
		{adSchemaTableConstraints, &DBSCHEMA_TABLE_CONSTRAINTS}, {adSchemaColumnsDomainUsage, &DBSCHEMA_COLUMN_DOMAIN_USAGE},
		{adSchemaIndexes, &DBSCHEMA_INDEXES}, {adSchemaColumnPrivileges, &DBSCHEMA_COLUMN_PRIVILEGES}, {adSchemaTablePrivileges, &DBSCHEMA_TABLE_PRIVILEGES},
		{adSchemaUsagePrivileges, &DBSCHEMA_USAGE_PRIVILEGES}, {adSchemaProcedures, &DBSCHEMA_PROCEDURES}, {adSchemaSchemata, &DBSCHEMA_SCHEMATA},
		{adSchemaSQLLanguages, &DBSCHEMA_SQL_LANGUAGES}, {adSchemaStatistics, &DBSCHEMA_STATISTICS}, {adSchemaTables, &DBSCHEMA_TABLES},
		{adSchemaTranslations, &DBSCHEMA_TRANSLATIONS}, {adSchemaProviderTypes, &DBSCHEMA_PROVIDER_TYPES}, {adSchemaViews, &DBSCHEMA_VIEWS},
		{adSchemaViewColumnUsage, &DBSCHEMA_VIEW_COLUMN_USAGE}, {adSchemaViewTableUsage, &DBSCHEMA_VIEW_TABLE_USAGE},
		{adSchemaProcedureParameters, &DBSCHEMA_PROCEDURE_PARAMETERS}, {adSchemaForeignKeys, &DBSCHEMA_FOREIGN_KEYS},
		{adSchemaPrimaryKeys, &DBSCHEMA_PRIMARY_KEYS}, {adSchemaProcedureColumns, &DBSCHEMA_PROCEDURE_COLUMNS},
	};
	connection *const self = (connection *)face;
	const GUID *wanted = NULL;
	IDBSchemaRowset *describer;
	SAFEARRAY *given = NULL;
	recordset *made = NULL;
	IUnknown *rows = NULL;
	VARIANT *items = NULL;
	LONG first = 0, last = -1;
	HRESULT status;
	GUID own;
	int index;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!self->session)
		return fail(adErrObjectClosed);
	for (index = 0; index < (int)ARRAYSIZE(schemas); ++index)
		if (schemas[index].schema == schema)
			wanted = schemas[index].id;
	if (schema == adSchemaProviderSpecific && V_VT(&id) == VT_BSTR && SUCCEEDED(CLSIDFromString(V_BSTR(&id), &own)))
		wanted = &own;
	if (!wanted)
		return fail(schema == adSchemaProviderSpecific ? adErrInvalidArgument : adErrFeatureNotAvailable);
	if (FAILED(IUnknown_QueryInterface(self->session, &IID_IDBSchemaRowset, (void **)&describer)))
		return fail(adErrFeatureNotAvailable);
	if (V_VT(&restrictions) & VT_ARRAY)
		given = V_VT(&restrictions) & VT_BYREF ? *V_ARRAYREF(&restrictions) : V_ARRAY(&restrictions);
	if (given && SafeArrayGetDim(given) == 1 && given->cbElements == sizeof(VARIANT)) {
		SafeArrayGetLBound(given, 1, &first);
		SafeArrayGetUBound(given, 1, &last);
		SafeArrayAccessData(given, (void **)&items);
	}
	SetErrorInfo(0, NULL);
	status = IDBSchemaRowset_GetRowset(describer, NULL, wanted, items ? last - first + 1 : 0, items, &IID_IRowset, 0, NULL, &rows);
	if (items)
		SafeArrayUnaccessData(given);
	IDBSchemaRowset_Release(describer);
	if (FAILED(status))
		return provider_failed(self, status == DB_E_NOTSUPPORTED ? fail(adErrFeatureNotAvailable) : status);
	if (SUCCEEDED(status = recordset_new(self, &made))) {
		made->lock = adLockReadOnly;
		made->cursor = adOpenStatic;
		if (SUCCEEDED(status = recordset_take(made, rows, NULL)))
			*out = (_ADORecordset *)made;
		else
			object_drop(made);
	}
	IUnknown_Release(rows);
	return status;
}

static HRESULT WINAPI connection_Cancel(_ADOConnection *face) { return S_OK; }

static _ConnectionVtbl connection_methods = {OBJECT_METHODS, connection_get_Properties, connection_get_ConnectionString,
	connection_put_ConnectionString, connection_get_CommandTimeout, connection_put_CommandTimeout, connection_get_ConnectionTimeout,
	connection_put_ConnectionTimeout, connection_get_Version, connection_Close, connection_Execute, connection_BeginTrans, connection_CommitTrans,
	connection_RollbackTrans, connection_Open, connection_get_Errors, connection_get_DefaultDatabase, connection_put_DefaultDatabase,
	connection_get_IsolationLevel, connection_put_IsolationLevel, connection_get_Attributes, connection_put_Attributes, connection_get_CursorLocation,
	connection_put_CursorLocation, connection_get_Mode, connection_put_Mode, connection_get_Provider, connection_put_Provider, connection_get_State,
	connection_OpenSchema, connection_Cancel};

OTHER_FACE(connection, construction, ADOConnectionConstruction)

static HRESULT give_unknown(IUnknown *from, IUnknown **out)
{
	if (!out)
		return E_POINTER;
	if ((*out = from))
		IUnknown_AddRef(from);
	return S_OK;
}

static HRESULT WINAPI construction_get_DSO(ADOConnectionConstruction *face, IUnknown **out)
{
	return give_unknown((IUnknown *)CONTAINING_RECORD(face, connection, construction)->source, out);
}

static HRESULT WINAPI construction_get_Session(ADOConnectionConstruction *face, IUnknown **out)
{
	return give_unknown(CONTAINING_RECORD(face, connection, construction)->session, out);
}

static HRESULT WINAPI construction_WrapDSOandSession(ADOConnectionConstruction *face, IUnknown *source, IUnknown *session)
{
	connection *const self = CONTAINING_RECORD(face, connection, construction);
	HRESULT status;
	if (self->session)
		return fail(adErrObjectOpen);
	if (!source || !session)
		return fail(adErrInvalidArgument);
	if (FAILED(status = IUnknown_QueryInterface(source, &IID_IDBInitialize, (void **)&self->source)))
		return status;
	self->session = session;
	IUnknown_AddRef(session);
	return S_OK;
}

static ADOConnectionConstructionVtbl construction_methods = {construction_QueryInterface, construction_AddRef, construction_Release, construction_get_DSO,
	construction_get_Session, construction_WrapDSOandSession};

OTHER_FACE(connection, points, IConnectionPointContainer)

static HRESULT WINAPI points_EnumConnectionPoints(IConnectionPointContainer *face, IEnumConnectionPoints **out)
{
	return sinks_points(&CONTAINING_RECORD(face, connection, points)->listeners, face, CONNECTION_EVENTS, out);
}

static HRESULT WINAPI points_FindConnectionPoint(IConnectionPointContainer *face, REFIID riid, IConnectionPoint **out)
{
	return sinks_point(&CONTAINING_RECORD(face, connection, points)->listeners, face, CONNECTION_EVENTS, riid, out);
}

static IConnectionPointContainerVtbl points_methods = {points_QueryInterface, points_AddRef, points_Release, points_EnumConnectionPoints,
	points_FindConnectionPoint};

HRESULT connection_create(IUnknown *outer, REFIID riid, void **out)
{
	/* What a program sets before there is a provider to ask is handed over when it opens. */
	static const struct {
		const WCHAR *name;
		DBPROPID id;
		DBTYPE type;
	} early[] = {
		{L"Data Source", DBPROP_INIT_DATASOURCE, DBTYPE_BSTR}, {L"User ID", DBPROP_AUTH_USERID, DBTYPE_BSTR}, {L"Password", DBPROP_AUTH_PASSWORD, DBTYPE_BSTR},
		{L"Initial Catalog", DBPROP_INIT_CATALOG, DBTYPE_BSTR}, {L"Extended Properties", DBPROP_INIT_PROVIDERSTRING, DBTYPE_BSTR},
		{L"Prompt", DBPROP_INIT_PROMPT, DBTYPE_I2}, {L"Window Handle", DBPROP_INIT_HWND, sizeof(void *) == 8 ? DBTYPE_I8 : DBTYPE_I4},
		{L"Integrated Security", DBPROP_AUTH_INTEGRATED, DBTYPE_BSTR}, {L"Persist Security Info", DBPROP_AUTH_PERSIST_SENSITIVE_AUTHINFO, DBTYPE_BOOL},
		{L"Location", DBPROP_INIT_LOCATION, DBTYPE_BSTR}, {L"Locale Identifier", DBPROP_INIT_LCID, DBTYPE_I4},
	};
	connection *const self = allocate(sizeof *self);
	HRESULT status;
	int index;
	if (!self)
		return E_OUTOFMEMORY;
	object_start(&self->base, &connection_methods, &connection_kind, NULL);
	self->construction.lpVtbl = &construction_methods;
	self->points.lpVtbl = &points_methods;
	errors_start(&self->errors, &self->base);
	properties_start(&self->properties, &self->base);
	self->timeout = 30;
	self->connect_timeout = 15;
	self->isolation = adXactCursorStability;
	self->location = adUseServer;
	for (index = 0; index < (int)ARRAYSIZE(early); ++index) {
		const property_place place = {NULL, DBPROPSET_DBINIT, early[index].id};
		properties_add(&self->properties, early[index].name, early[index].type, adPropRead | adPropWrite | adPropOptional, NULL, &place);
	}
	status = object_query(self, riid, out);
	object_drop(self);
	return status;
}

HRESULT connection_of(const VARIANT *from, connection **out)
{
	_ADOConnection *known;
	connection *made;
	HRESULT status;
	*out = NULL;
	while (V_VT(from) == (VT_BYREF | VT_VARIANT))
		from = V_VARIANTREF(from);
	if (V_VT(from) == VT_DISPATCH || V_VT(from) == VT_UNKNOWN || V_VT(from) == (VT_BYREF | VT_DISPATCH)) {
		IUnknown *const what = V_VT(from) & VT_BYREF ? (IUnknown *)*V_DISPATCHREF(from) : V_UNKNOWN(from);
		if (!what)
			return S_OK;
		if (FAILED(IUnknown_QueryInterface(what, &IID__Connection, (void **)&known)))
			return fail(adErrInvalidConnection);
		if ((void *)known->lpVtbl != (void *)&connection_methods) {
			known->lpVtbl->Release(known);
			return fail(adErrInvalidConnection);
		}
		*out = (connection *)known;
		return S_OK;
	}
	if (V_VT(from) != VT_BSTR && V_VT(from) != (VT_BYREF | VT_BSTR))
		return fail(adErrInvalidConnection);
	if (FAILED(status = connection_create(NULL, &IID__Connection, (void **)&made)))
		return status;
	if (FAILED(status = connection_open(made, V_VT(from) & VT_BYREF ? *V_BSTRREF(from) : V_BSTR(from), NULL, NULL))) {
		object_drop(made);
		return status;
	}
	*out = made;
	return S_OK;
}

void connection_quotes(connection *self, WCHAR *prefix, WCHAR *suffix)
{
	const DBLITERAL wanted[] = {DBLITERAL_QUOTE_PREFIX, DBLITERAL_QUOTE_SUFFIX};
	DBLITERALINFO *infos = NULL;
	OLECHAR *texts = NULL;
	IDBInfo *describer;
	ULONG count = 0;
	*prefix = *suffix = 0;
	if (!self->source || FAILED(IDBInitialize_QueryInterface(self->source, &IID_IDBInfo, (void **)&describer)))
		return;
	IDBInfo_GetLiteralInfo(describer, ARRAYSIZE(wanted), wanted, &count, &infos, &texts);
	if (count && infos[0].fSupported && infos[0].pwszLiteralValue && *infos[0].pwszLiteralValue != ' ')
		lstrcpynW(prefix, infos[0].pwszLiteralValue, 4);
	lstrcpynW(suffix, count > 1 && infos[1].fSupported && infos[1].pwszLiteralValue && *infos[1].pwszLiteralValue != ' ' ? infos[1].pwszLiteralValue : prefix, 4);
	CoTaskMemFree(infos);
	CoTaskMemFree(texts);
	IDBInfo_Release(describer);
}
