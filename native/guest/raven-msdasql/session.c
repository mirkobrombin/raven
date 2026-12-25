/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msdasql component: the session, in which commands run and transactions are open. */
#include "provider.h"

HRESULT session_query(session *self, REFIID riid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IGetDataSource) ? (void *)&self->origin :
		IsEqualGUID(riid, &IID_IOpenRowset) ? (void *)&self->opener : IsEqualGUID(riid, &IID_ISessionProperties) ? (void *)&self->properties :
		IsEqualGUID(riid, &IID_IDBCreateCommand) ? (void *)&self->commands : IsEqualGUID(riid, &IID_IDBSchemaRowset) ? (void *)&self->schemas :
		IsEqualGUID(riid, &IID_ITransactionLocal) || IsEqualGUID(riid, &IID_ITransaction) ? (void *)&self->transaction :
		IsEqualGUID(riid, &IID_ISupportErrorInfo) ? (void *)&self->support : NULL;
	if (!*out)
		return E_NOINTERFACE;
	session_add(self);
	return S_OK;
}

ULONG session_add(session *self) { return InterlockedIncrement(&self->references); }

ULONG session_drop(session *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	if (self->level) {
		SQLEndTran(SQL_HANDLE_DBC, self->owner->connection, SQL_ROLLBACK);
		SQLSetConnectAttrW(self->owner->connection, SQL_ATTR_AUTOCOMMIT, (SQLPOINTER)SQL_AUTOCOMMIT_ON, 0);
	}
	bag_end(&self->values);
	source_drop(self->owner);
	release_memory(self);
	InterlockedDecrement(&objects);
	return 0;
}

FACE(session, origin, IGetDataSource)
FACE(session, opener, IOpenRowset)
FACE(session, properties, ISessionProperties)
FACE(session, commands, IDBCreateCommand)
FACE(session, schemas, IDBSchemaRowset)
FACE(session, transaction, ITransactionLocal)
FACE(session, support, ISupportErrorInfo)

static HRESULT WINAPI origin_GetDataSource(IGetDataSource *face, REFIID riid, IUnknown **out)
{
	return source_query(CONTAINING_RECORD(face, session, origin)->owner, riid, (void **)out);
}

static IGetDataSourceVtbl origin_methods = {origin_QueryInterface, origin_AddRef, origin_Release, origin_GetDataSource};

/* The table, every column and row of it. */
static HRESULT WINAPI opener_OpenRowset(IOpenRowset *face, IUnknown *outer, DBID *table, DBID *index, REFIID riid, ULONG count, DBPROPSET *sets, IUnknown **out)
{
	static const WCHAR all[] = L"SELECT * FROM ";
	session *const self = CONTAINING_RECORD(face, session, opener);
	statement *from;
	bag values;
	WCHAR *text;
	HRESULT status;
	if (out)
		*out = NULL;
	if (outer)
		return DB_E_NOAGGREGATION;
	if (index)
		return DB_E_NOINDEX;
	if (!table || table->eKind != DBKIND_NAME || !table->uName.pwszName || !*table->uName.pwszName)
		return DB_E_NOTABLE;
	if (FAILED(status = bag_start(&values, rowset_properties, rowset_property_count)))
		return status;
	status = bag_set(&values, count, sets);
	if (SUCCEEDED(status) && out) {
		if (!(text = allocate((ARRAYSIZE(all) + lstrlenW(table->uName.pwszName)) * sizeof(WCHAR)))) {
			status = E_OUTOFMEMORY;
		} else if (SUCCEEDED(status = create_statement(self, &from))) {
			lstrcatW(lstrcpyW(text, all), table->uName.pwszName);
			status = SQL_SUCCEEDED(statement_run(from, text)) ? statement_rowset(self, NULL, from, &values, riid, out) :
				fail(SQL_HANDLE_STMT, from->handle, &IID_IOpenRowset);
			statement_drop(from);
		}
		release_memory(text);
	}
	bag_end(&values);
	return status;
}

static IOpenRowsetVtbl opener_methods = {opener_QueryInterface, opener_AddRef, opener_Release, opener_OpenRowset};

static HRESULT WINAPI properties_GetProperties(ISessionProperties *face, ULONG count, const DBPROPIDSET *sets, ULONG *out_count, DBPROPSET **out)
{
	return bag_get(&CONTAINING_RECORD(face, session, properties)->values, count, sets, out_count, out, NULL, NULL);
}

static LONG isolation_of(LONG level)
{
	return level & DBPROPVAL_TI_SERIALIZABLE ? SQL_TXN_SERIALIZABLE : level & DBPROPVAL_TI_REPEATABLEREAD ? SQL_TXN_REPEATABLE_READ :
		level & DBPROPVAL_TI_READCOMMITTED ? SQL_TXN_READ_COMMITTED : level & DBPROPVAL_TI_READUNCOMMITTED ? SQL_TXN_READ_UNCOMMITTED : 0;
}

static HRESULT WINAPI properties_SetProperties(ISessionProperties *face, ULONG count, DBPROPSET *sets)
{
	session *const self = CONTAINING_RECORD(face, session, properties);
	const HRESULT status = bag_set(&self->values, count, sets);
	const LONG level = isolation_of(bag_number(&self->values, &DBPROPSET_SESSION, DBPROP_SESS_AUTOCOMMITISOLEVELS, 0));
	if (SUCCEEDED(status) && level && !self->level)
		SQLSetConnectAttrW(self->owner->connection, SQL_ATTR_TXN_ISOLATION, (SQLPOINTER)(LONG_PTR)level, 0);
	return status;
}

static ISessionPropertiesVtbl properties_methods = {properties_QueryInterface, properties_AddRef, properties_Release, properties_GetProperties,
	properties_SetProperties};

static HRESULT WINAPI commands_CreateCommand(IDBCreateCommand *face, IUnknown *outer, REFIID riid, IUnknown **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return outer ? DB_E_NOAGGREGATION : create_command(CONTAINING_RECORD(face, session, commands), riid, out);
}

static IDBCreateCommandVtbl commands_methods = {commands_QueryInterface, commands_AddRef, commands_Release, commands_CreateCommand};

static HRESULT WINAPI schemas_GetRowset(IDBSchemaRowset *face, IUnknown *outer, REFGUID schema, ULONG count, const VARIANT *restrictions, REFIID riid,
	ULONG set_count, DBPROPSET *sets, IUnknown **out)
{
	if (!out || (count && !restrictions))
		return E_INVALIDARG;
	*out = NULL;
	return outer ? DB_E_NOAGGREGATION : open_schema(CONTAINING_RECORD(face, session, schemas), schema, count, restrictions, riid, out);
}

static HRESULT WINAPI schemas_GetSchemas(IDBSchemaRowset *face, ULONG *count, GUID **out, ULONG **restrictions)
{
	return count && out ? list_schemas(count, out, restrictions) : E_INVALIDARG;
}

static IDBSchemaRowsetVtbl schemas_methods = {schemas_QueryInterface, schemas_AddRef, schemas_Release, schemas_GetRowset, schemas_GetSchemas};

/* Transactions do not nest: ODBC has one for each connection. */
static HRESULT end_transaction(session *self, BOOL commit, BOOL again)
{
	if (!self->level)
		return XACT_E_NOTRANSACTION;
	if (!SQL_SUCCEEDED(SQLEndTran(SQL_HANDLE_DBC, self->owner->connection, commit ? SQL_COMMIT : SQL_ROLLBACK)))
		return fail(SQL_HANDLE_DBC, self->owner->connection, &IID_ITransactionLocal);
	if (!again) {
		self->level = 0;
		SQLSetConnectAttrW(self->owner->connection, SQL_ATTR_AUTOCOMMIT, (SQLPOINTER)SQL_AUTOCOMMIT_ON, 0);
	}
	return S_OK;
}

static HRESULT WINAPI transaction_Commit(ITransactionLocal *face, WINBOOL again, DWORD how, DWORD reserved)
{
	return end_transaction(CONTAINING_RECORD(face, session, transaction), TRUE, again);
}

static HRESULT WINAPI transaction_Abort(ITransactionLocal *face, BOID *reason, WINBOOL again, WINBOOL asynchronous)
{
	return end_transaction(CONTAINING_RECORD(face, session, transaction), FALSE, again);
}

static HRESULT WINAPI transaction_GetTransactionInfo(ITransactionLocal *face, XACTTRANSINFO *out)
{
	session *const self = CONTAINING_RECORD(face, session, transaction);
	if (!out)
		return E_INVALIDARG;
	if (!self->level)
		return XACT_E_NOTRANSACTION;
	ZeroMemory(out, sizeof *out);
	out->isoLevel = bag_number(&self->values, &DBPROPSET_SESSION, DBPROP_SESS_AUTOCOMMITISOLEVELS, 0);
	return S_OK;
}

static HRESULT WINAPI transaction_GetOptionsObject(ITransactionLocal *face, ITransactionOptions **out)
{
	if (out)
		*out = NULL;
	return DB_E_NOTSUPPORTED;
}

static HRESULT WINAPI transaction_StartTransaction(ITransactionLocal *face, ISOLEVEL level, ULONG flags, ITransactionOptions *options, ULONG *out)
{
	session *const self = CONTAINING_RECORD(face, session, transaction);
	const LONG wanted = isolation_of(level);
	if (self->level)
		return XACT_E_XTIONEXISTS;
	if (wanted)
		SQLSetConnectAttrW(self->owner->connection, SQL_ATTR_TXN_ISOLATION, (SQLPOINTER)(LONG_PTR)wanted, 0);
	if (!SQL_SUCCEEDED(SQLSetConnectAttrW(self->owner->connection, SQL_ATTR_AUTOCOMMIT, (SQLPOINTER)SQL_AUTOCOMMIT_OFF, 0)))
		return fail(SQL_HANDLE_DBC, self->owner->connection, &IID_ITransactionLocal);
	self->level = 1;
	if (out)
		*out = 1;
	return S_OK;
}

static ITransactionLocalVtbl transaction_methods = {transaction_QueryInterface, transaction_AddRef, transaction_Release, transaction_Commit,
	transaction_Abort, transaction_GetTransactionInfo, transaction_GetOptionsObject, transaction_StartTransaction};

static HRESULT WINAPI support_Interface(ISupportErrorInfo *face, REFIID riid) { return S_OK; }

static ISupportErrorInfoVtbl support_methods = {support_QueryInterface, support_AddRef, support_Release, support_Interface};

HRESULT create_session(source *owner, REFIID riid, IUnknown **out)
{
	session *const self = allocate(sizeof *self);
	HRESULT status;
	if (!self)
		return E_OUTOFMEMORY;
	self->origin.lpVtbl = &origin_methods;
	self->opener.lpVtbl = &opener_methods;
	self->properties.lpVtbl = &properties_methods;
	self->commands.lpVtbl = &commands_methods;
	self->schemas.lpVtbl = &schemas_methods;
	self->transaction.lpVtbl = &transaction_methods;
	self->support.lpVtbl = &support_methods;
	self->references = 1;
	self->owner = owner;
	source_add(owner);
	InterlockedIncrement(&objects);
	status = bag_start(&self->values, session_properties, session_property_count);
	if (SUCCEEDED(status))
		status = session_query(self, riid, (void **)out);
	session_drop(self);
	return status;
}
