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
