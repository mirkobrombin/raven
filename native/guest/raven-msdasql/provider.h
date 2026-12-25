/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msdasql component: the OLE DB provider for ODBC. A data source is a connection of ODBC, a command one of its statements, and a rowset
 * reads the rows of a statement or holds rows that were made in memory. */
#ifndef RAVEN_MSDASQL_PROVIDER_H
#define RAVEN_MSDASQL_PROVIDER_H

#define COBJMACROS
#include <windows.h>
#include <oledb.h>
#include <oledberr.h>
#include <msdaguid.h>
#include <msdasql.h>
#include <sql.h>
#include <sqlext.h>
#include <sqlucode.h>

#ifndef CONTAINING_RECORD
#define CONTAINING_RECORD(address, type, field) ((type *)((char *)(address) - offsetof(type, field)))
#endif

/* An interface `member` of an object whose `object`_query, _add and _drop are its IUnknown. */
#define FACE(object, member, type) \
	static HRESULT WINAPI member##_QueryInterface(type *face, REFIID riid, void **out) \
	{ \
		return object##_query(CONTAINING_RECORD(face, object, member), riid, out); \
	} \
	static ULONG WINAPI member##_AddRef(type *face) { return object##_add(CONTAINING_RECORD(face, object, member)); } \
	static ULONG WINAPI member##_Release(type *face) { return object##_drop(CONTAINING_RECORD(face, object, member)); }

extern LONG objects;

/* main.c */
void *allocate(size_t size);
void release_memory(void *block);
/* The library that turns a value of one type into another: like IDataConvert::DataConvert, and whether it can. */
DBSTATUS convert_value(DBTYPE from, DBTYPE to, DBLENGTH length, DBLENGTH *out_length, const void *data, void *out, DBLENGTH room, BYTE precision, BYTE scale);
HRESULT can_convert(DBTYPE from, DBTYPE to);

/* properties.c */
typedef struct {
	const GUID *set;
	DBPROPID id;
	VARTYPE type;
	DBPROPFLAGS flags;
	const WCHAR *name;
	/* What a number, or a text of a constant, is until it is set. */
	LONG number;
	const WCHAR *text;
} property;

typedef struct {
	const property *known;
	int count;
	VARIANT *values;
} bag;

/* Looks up a property that is not simply kept; FALSE leaves it to the bag. */
typedef BOOL (*property_reader)(void *owner, const property *which, VARIANT *out);

extern const property source_properties[], session_properties[], rowset_properties[];
extern const int source_property_count, session_property_count, rowset_property_count;
HRESULT bag_start(bag *self, const property *known, int count);
void bag_end(bag *self);
VARIANT *bag_find(const bag *self, const GUID *set, DBPROPID id);
LONG bag_number(const bag *self, const GUID *set, DBPROPID id, LONG otherwise);
const WCHAR *bag_text(const bag *self, const GUID *set, DBPROPID id);
HRESULT bag_get(const bag *self, ULONG set_count, const DBPROPIDSET *sets, ULONG *out_count, DBPROPSET **out, property_reader reader, void *owner);
HRESULT bag_info(const bag *self, ULONG set_count, const DBPROPIDSET *sets, ULONG *out_count, DBPROPINFOSET **out, OLECHAR **texts);
HRESULT bag_set(bag *self, ULONG count, DBPROPSET *sets);

/* errors.c: turns what ODBC says of a handle into the error of the thread, and into the code that stands for it. */
HRESULT fail(SQLSMALLINT kind, SQLHANDLE handle, REFIID iid);
HRESULT fail_with(HRESULT status, REFIID iid, const WCHAR *text);
HRESULT create_lookup(IUnknown *outer, REFIID riid, void **out);

/* source.c */
typedef struct {
	IDBInitialize starter;
	IDBProperties properties;
	IDBCreateSession sessions;
	IDBInfo literals;
	IPersist persist;
	ISupportErrorInfo support;
	LONG references;
	SQLHENV environment;
	SQLHDBC connection;
	BOOL connected;
	bag values;
} source;

HRESULT create_source(IUnknown *outer, REFIID riid, void **out);
HRESULT source_query(source *self, REFIID riid, void **out);
ULONG source_add(source *self);
ULONG source_drop(source *self);

/* session.c */
typedef struct {
	IGetDataSource origin;
	IOpenRowset opener;
	ISessionProperties properties;
	IDBCreateCommand commands;
	IDBSchemaRowset schemas;
	ITransactionLocal transaction;
	ISupportErrorInfo support;
	LONG references, level;
	source *owner;
	bag values;
} session;

HRESULT create_session(source *owner, REFIID riid, IUnknown **out);
HRESULT session_query(session *self, REFIID riid, void **out);
ULONG session_add(session *self);
ULONG session_drop(session *self);

/* statement.c: a statement of ODBC that a command, its results and their rowsets share, with the parameters that were bound to it. */
typedef struct {
	SQLSMALLINT direction, c_type, sql_type, digits;
	SQLULEN size;
	SQLLEN room, length;
	void *data;
	/* What the library stores in the buffer, and where the caller wants what comes out. */
	DBTYPE type;
	const DBBINDING *binding;
} parameter;

typedef struct {
	LONG references;
	session *owner;
	SQLHSTMT handle;
	parameter *parameters;
	DBBINDING *bindings;
	int parameter_count;
	void *caller_data;
	/* What it last ran, or NULL when that was prepared; it can run again while its first result is the current one. */
	WCHAR *words;
	BOOL repeatable;
	BOOL finished, broken;      /* `broken` when the driver failed to go on to the next result */
} statement;

HRESULT create_statement(session *owner, statement **out);
void statement_add(statement *self);
/* Runs these words, or what was prepared when there are none. */
SQLRETURN statement_run(statement *self, const WCHAR *words);
/* Runs the same once more, for a consumer that wants to read its rows from the start. */
HRESULT statement_again(statement *self, REFIID iid);
void statement_drop(statement *self);
void free_parameters(statement *self);
/* Hands out what the statement stored in its parameters. */
void statement_outputs(statement *self);
/* Goes on to the next result; FALSE when there is none. */
BOOL statement_more(statement *self);

/* accessor.c: the bindings a consumer made. */
typedef struct {
	LONG references;
	DBACCESSORFLAGS flags;
	DBCOUNTITEM count;
	DBBINDING bindings[1];
} accessor;

typedef struct {
	accessor **items;
	int count;
} accessor_list;

HRESULT accessor_make(accessor_list *list, DBACCESSORFLAGS flags, DBCOUNTITEM count, const DBBINDING *bindings, HACCESSOR *out, DBBINDSTATUS *states);
accessor *accessor_find(const accessor_list *list, HACCESSOR handle);
HRESULT accessor_add(const accessor_list *list, HACCESSOR handle, DBREFCOUNT *count);
HRESULT accessor_release(accessor_list *list, HACCESSOR handle, DBREFCOUNT *count);
HRESULT accessor_bindings(const accessor_list *list, HACCESSOR handle, DBACCESSORFLAGS *flags, DBCOUNTITEM *count, DBBINDING **out);
void accessor_clear(accessor_list *list);
/* Puts a value where a binding wants it, `base` being the start of the consumer's data. */
DBSTATUS bind_value(const DBBINDING *binding, BYTE *base, DBTYPE type, const void *data, DBLENGTH length, BOOL null);
DBSTATUS bind_status(const DBBINDING *binding, BYTE *base, DBSTATUS status);

/* column.c */
typedef struct {
	WCHAR *name, *base_name, *base_table, *base_schema, *base_catalog;
	DBTYPE type;
	DBCOLUMNFLAGS flags;
	DBLENGTH size;
	BYTE precision, scale;
	BOOL automatic, key;
	/* A column of a rowset about columns or schemas has an identity of OLE DB's own. */
	const DBID *id;
} column;

DBTYPE type_of_sql(SQLSMALLINT type, BOOL unsigned_value);
void sql_of_type(DBTYPE type, SQLSMALLINT *c_type, SQLSMALLINT *sql_type);
HRESULT read_columns(statement *from, column **out, int *count);
void free_columns(column *columns, int count);
WCHAR *copy_text(const WCHAR *text);
HRESULT column_info(const column *columns, int count, DBORDINAL *out_count, DBCOLUMNINFO **out, OLECHAR **texts);
HRESULT map_columns(const column *columns, int count, DBORDINAL id_count, const DBID *ids, DBORDINAL *out);

/* rowset.c */
typedef struct {
	DBTYPE type;
	const WCHAR *text;
	LONG number;
	BOOL null;
} cell;

typedef struct rowset rowset;

/* A rowset takes over the columns. It reads the rows of `from`, or has those that are added to it when there is no statement. */
HRESULT create_rowset(session *owner, IUnknown *maker, statement *from, column *columns, int count, const bag *values, rowset **out);
HRESULT rowset_append(rowset *self, const cell *cells);
HRESULT rowset_query(rowset *self, REFIID riid, void **out);
ULONG rowset_drop(rowset *self);
HRESULT statement_rowset(session *owner, IUnknown *maker, statement *from, const bag *values, REFIID riid, IUnknown **out);

/* parameter.c: what a consumer or the driver says of the parameters of a command, and the values that go into them. */
typedef struct {
	WCHAR *name;
	DBTYPE type;
	DBPARAMFLAGS flags;
	DBLENGTH size;
	BYTE precision, scale;
	BOOL known;
} declaration;

typedef struct {
	declaration *items;
	int count;
} declaration_list;

void clear_declarations(declaration_list *list);
HRESULT declare_parameters(declaration_list *list, DB_UPARAMS count, const DB_UPARAMS *ordinals, const DBPARAMBINDINFO *infos);
/* Asks the driver for the parameters of a prepared statement. */
HRESULT derive_parameters(declaration_list *list, statement *from);
HRESULT describe_parameters(const declaration_list *list, DB_UPARAMS *count, DBPARAMINFO **out, OLECHAR **names);
HRESULT bind_parameters(statement *self, const declaration_list *list, const accessor *wanted, void *data);

/* command.c, results.c, schema.c */
HRESULT create_command(session *owner, REFIID riid, IUnknown **out);
HRESULT create_results(session *owner, IUnknown *maker, statement *from, const bag *values, REFIID riid, IUnknown **out);
HRESULT open_schema(session *owner, REFGUID schema, ULONG count, const VARIANT *restrictions, REFIID riid, IUnknown **out);
HRESULT list_schemas(ULONG *count, GUID **schemas, ULONG **restrictions);

#endif
