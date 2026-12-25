/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: ActiveX Data Objects over OLE DB. A recordset keeps the rows it has read, so that it moves, sorts, filters and
 * lives on without its connection, and writes changes back as statements of SQL. */
#ifndef RAVEN_MSADO15_ADO_H
#define RAVEN_MSADO15_ADO_H

#define COBJMACROS
#include <windows.h>
#include <oledb.h>
#include <oledberr.h>
#include <msdaguid.h>
#include <ocidl.h>
#include <olectl.h>
#include <shlwapi.h>
#include <stddef.h>
/* The interfaces most programs know: those of ADO 2.8, whose numbers are as wide as pointers. */
#include <tchar.h>
#define _ADOCommand _Command
#define _ADOConnection _Connection
#define _ADORecord _Record
#define _ADOStream _Stream
#define _ADORecordset _Recordset
#define _ADOParameter _Parameter
#define ADOError Error
#define ADOErrors Errors
#define ADOField Field
#define ADOFields Fields
#define ADOParameters Parameters
#define ADOProperty Property
#define ADOProperties Properties
#include <adoint_backcompat.h>

#ifndef CONTAINING_RECORD
#define CONTAINING_RECORD(address, type, field) ((type *)((char *)(address) - offsetof(type, field)))
#endif

extern HINSTANCE module;
extern LONG objects;

/* main.c */
void *allocate(size_t size);
void release_memory(void *block);
WCHAR *copy_text(const WCHAR *text);
BSTR text_of(const WCHAR *text);

/* object.c: what every object of ADO begins with. One with an owner lives as long as the owner does, which its users keep. */
typedef struct object object;

typedef struct {
	const char *name;
	/* The interface of the object and those it extends, the widest first. */
	const IID *iids[6];
	void (*end)(object *self);
	/* The other interfaces of the object. */
	HRESULT (*more)(object *self, REFIID riid, void **out);
	/* The arguments the default member takes itself; any more are for the default member of what it gives: rows("name"). */
	int takes;
	/* What a collection finds the object by. */
	const WCHAR *(*called)(const object *self);
	/* The member whose second argument means everything when it is left out, or none. */
	DISPID whole;
} kind;

struct object {
	IDispatch face;
	ISupportErrorInfo support;
	const kind *is;
	object *owner;
	LONG references;
};

void object_start(object *self, const void *methods, const kind *is, object *owner);
/* Cuts an object off from its owner, which may go away; it ends once nobody uses it. */
void object_detach(object *self);
HRESULT WINAPI object_query(void *face, REFIID riid, void **out);
ULONG WINAPI object_add(void *face);
ULONG WINAPI object_drop(void *face);
HRESULT WINAPI object_count_info(void *face, UINT *count);
HRESULT WINAPI object_info(void *face, UINT index, LCID locale, ITypeInfo **out);
HRESULT WINAPI object_names(void *face, REFIID riid, LPOLESTR *names, UINT count, LCID locale, DISPID *ids);
HRESULT WINAPI object_invoke(void *face, DISPID id, REFIID riid, LCID locale, WORD flags, DISPPARAMS *arguments, VARIANT *result, EXCEPINFO *problem, UINT *wrong);
#define OBJECT_METHODS (void *)object_query, (void *)object_add, (void *)object_drop, (void *)object_count_info, (void *)object_info, (void *)object_names, \
	(void *)object_invoke
/* An interface `member` of an object of type `type` besides its first. */
#define OTHER_FACE(type, member, iface) \
	static HRESULT WINAPI member##_QueryInterface(iface *face, REFIID riid, void **out) { return object_query(CONTAINING_RECORD(face, type, member), riid, out); } \
	static ULONG WINAPI member##_AddRef(iface *face) { return object_add(CONTAINING_RECORD(face, type, member)); } \
	static ULONG WINAPI member##_Release(iface *face) { return object_drop(CONTAINING_RECORD(face, type, member)); }
/* The same for an interface with the members of IDispatch, which are those of the object. */
#define OTHER_DISPATCH(type, member, iface) \
	OTHER_FACE(type, member, iface) \
	static HRESULT WINAPI member##_GetTypeInfoCount(iface *face, UINT *count) { return object_count_info(CONTAINING_RECORD(face, type, member), count); } \
	static HRESULT WINAPI member##_GetTypeInfo(iface *face, UINT index, LCID locale, ITypeInfo **out) \
	{ return object_info(CONTAINING_RECORD(face, type, member), index, locale, out); } \
	static HRESULT WINAPI member##_GetIDsOfNames(iface *face, REFIID riid, LPOLESTR *names, UINT count, LCID locale, DISPID *ids) \
	{ return object_names(CONTAINING_RECORD(face, type, member), riid, names, count, locale, ids); } \
	static HRESULT WINAPI member##_Invoke(iface *face, DISPID id, REFIID riid, LCID locale, WORD flags, DISPPARAMS *arguments, VARIANT *result, \
		EXCEPINFO *problem, UINT *wrong) \
	{ return object_invoke(CONTAINING_RECORD(face, type, member), id, riid, locale, flags, arguments, result, problem, wrong); }
#define DISPATCH_METHODS(member) member##_QueryInterface, member##_AddRef, member##_Release, member##_GetTypeInfoCount, member##_GetTypeInfo, \
	member##_GetIDsOfNames, member##_Invoke
void release_types(void);
/* An argument of a method that was left out. */
BOOL is_missing(const VARIANT *value);

/* collection.c: Fields, Parameters, Properties and Errors. */
typedef struct {
	object base;
	object **items;
	int count, room;
} collection;

HRESULT collection_add(collection *self, object *item);
void collection_remove(collection *self, int index);
void collection_clear(collection *self);
int collection_find(const collection *self, const VARIANT *index);
HRESULT collection_item(collection *self, const VARIANT *index, void **out);
HRESULT WINAPI collection_get_Count(void *face, long *out);
HRESULT WINAPI collection_NewEnum(void *face, IUnknown **out);
HRESULT WINAPI collection_Refresh(void *face);
#define COLLECTION_METHODS OBJECT_METHODS, (void *)collection_get_Count, (void *)collection_NewEnum, (void *)collection_Refresh

/* error.c */
typedef struct connection connection;

/* Leaves an error of ADO for the caller. */
HRESULT fail(HRESULT status);
/* What the provider said of its failure becomes the errors of the connection, if there is one. */
HRESULT provider_failed(connection *of, HRESULT status);
void errors_start(collection *self, object *owner);
/* The first error of the connection for an event, which the caller releases, or NULL. */
ADOError *first_error(connection *of);

/* property.c */
typedef struct {
	/* One of these takes and gives the values; none for a property that is just a value. */
	IUnknown *provider;
	GUID set;
	DBPROPID id;
} property_place;

void properties_start(collection *self, object *owner);
HRESULT properties_add(collection *self, const WCHAR *name, DBTYPE type, LONG attributes, const VARIANT *value, const property_place *place);
/* Adds all the properties a provider has for a data source, a session, a command or a rowset. */
void properties_fill(collection *self, IDBProperties *describer, IUnknown *holder, const DBPROPIDSET *sets, ULONG count);
/* Hands those that were set before there was anything to set them on. */
HRESULT properties_apply(collection *self, IUnknown *holder);

/* run.c: a command text with its arguments, executed. */
typedef struct {
	const WCHAR *name;
	DBTYPE type;
	ParameterDirectionEnum direction;
	ADO_LONGPTR size;
	BYTE precision, scale;
	BOOL is_long;
	/* What goes in, and where what comes out goes; an object keeps the place alive. */
	const VARIANT *value;
	VARIANT *out;
	object *keeper;
} argument;

typedef struct execution execution;

typedef struct {
	const WCHAR *text;
	argument *arguments;
	int count;
	LONG timeout, most;
	BOOL prepared, no_rows;
	/* What was set for the command of OLE DB before there was one. */
	collection *properties;
	/* A command of OLE DB to reuse, and where it is left for the next time. */
	ICommandText **command;
} request;

void execution_add(execution *self);
void execution_drop(execution *self);
/* Runs a text. `rows` is the first rowset, or NULL. */
HRESULT run_request(connection *on, const request *what, LONG *affected, IUnknown **rows, execution **out);
/* The next result: S_OK, or DB_S_NORESULT after the last. */
HRESULT execution_next(execution *self, LONG *affected, IUnknown **rows);
DBTYPE bound_type(DataTypeEnum type);
/* The text of a statement for what a user calls a table, a procedure or a text. */
WCHAR *statement_text(const WCHAR *text, LONG options, BOOL table_first, BOOL returns, int count);

/* table.c: rows with their columns, which a recordset and its clones share. */
typedef struct column_data {
	WCHAR *name, *base_name, *base_table, *base_schema, *base_catalog;
	DataTypeEnum type;
	ADO_LONGPTR size;
	LONG attributes;
	BYTE precision, scale;
	BOOL key, automatic;
} column;

typedef struct {
	VARIANT *now;
	/* What the values were before changes that are still pending. */
	VARIANT *before;
	LONG status;
	/* Not among the rows any more, or only waiting to be deleted from the database. */
	BOOL removed;
	/* Part of the last batch that was written, taken back or read again. */
	BOOL touched;
} record;

typedef struct {
	LONG references;
	column *columns;
	int column_count;
	record **records;
	int count, room;
	IUnknown *rows;
	IRowset *reader;
	IAccessor *accessors;
	HACCESSOR accessor;
	BYTE *buffer;
	execution *from;
	BOOL whole, described;
	LONG most, removals;
} table;

table *table_new(void);
HRESULT table_from_rows(IUnknown *rows, execution *from, LONG most, table **out);
void table_add(table *self);
void table_drop(table *self);
HRESULT table_column(table *self, const WCHAR *name, DataTypeEnum type, ADO_LONGPTR size, LONG attributes);
/* Reads until there are more than `index` rows; FALSE when there are not so many. */
BOOL table_reach(table *self, int index, HRESULT *status);
/* Lets go of the provider's rows; those that were read stay. */
void table_close(table *self);
/* Finds out which table and column each column comes from. */
void table_describe(table *self);
record *table_append(table *self);
VARIANT *copy_values(const VARIANT *from, int count);
void free_values(VARIANT *values, int count);
/* A value as a column of the type holds it. */
HRESULT fit_value(const column *into, const VARIANT *from, VARIANT *out);

/* recordset.c */
typedef struct field field;

typedef struct {
	int *order;
	int count, room;
} rows_view;

typedef struct {
	int column;
	BOOL down;
} sort_key;

typedef struct criteria criteria;

typedef struct {
	object base;
	ADORecordsetConstruction construction;
	IConnectionPointContainer points;
	collection fields, properties;
	table *data;
	connection *active;
	object *command;
	WCHAR *source;
	/* The rows in the order and choice of this recordset, how many of the table's were looked at for it, and where it stands. */
	rows_view view;
	int seen, position;
	CursorTypeEnum cursor;
	LockTypeEnum lock;
	CursorLocationEnum location;
	ADO_LONGPTR most;
	LONG page, cache, options;
	MarshalOptionsEnum marshal;
	BOOL stay, fabricated, open;
	/* The row it stands on was deleted: `position` is that of the row after it. */
	BOOL gone;
	LONG removals;
	execution *results;
	VARIANT filter;
	criteria *chosen;
	WCHAR *sorting, *path, *member;
	sort_key keys[16];
	int key_count;
	/* The row that is being changed, what it was, and where the recordset stood before it was added. */
	record *edited;
	VARIANT *kept;
	BOOL adding;
	int from;
	struct sinks *listeners;
} recordset;

HRESULT recordset_new(connection *on, recordset **out);
/* Opens a recordset on rows of a provider. */
HRESULT recordset_take(recordset *self, IUnknown *rows, execution *from);
HRESULT recordset_open_command(recordset *self, object *command, LONG options);
void recordset_reset(recordset *self);
record *recordset_current(const recordset *self);
HRESULT recordset_reach(recordset *self, int index, BOOL *there);
HRESULT recordset_begin_edit(recordset *self);
/* Chooses and sorts the rows anew. */
HRESULT recordset_rebuild(recordset *self);
/* Opens a recordset on rows that are all in memory. */
HRESULT recordset_hold(recordset *self, table *data);
BOOL is_recordset(IUnknown *what, recordset **out);
HRESULT recordset_create(IUnknown *outer, REFIID riid, void **out);

/* field.c */
struct field {
	object base;
	recordset *of;
	int column;
	/* How much of the value of `chunked` was given in pieces, and whether pieces are being added to it. */
	LONG given;
	BOOL adding;
	const record *chunked;
	collection properties;
};

HRESULT field_set(recordset *of, int column, const VARIANT *value);
HRESULT field_get(recordset *of, int column, VARIANT *out);
/* The column a name, a number or a field stands for, or an error. */
HRESULT field_column(recordset *of, const VARIANT *index, int *column);

void fields_start(collection *self, object *owner);
HRESULT fields_fill(recordset *of);
void fields_empty(recordset *of);

/* find.c: conditions such as "City = 'Rome' AND Age > 30". */
HRESULT criteria_parse(const table *over, const WCHAR *text, criteria **out);
void criteria_free(criteria *self);
BOOL criteria_match(const criteria *self, const record *row);
/* Below 0, 0 or above; a value that is not there comes first. */
int compare_values(const VARIANT *one, const VARIANT *other);
int find_column(const table *in, const WCHAR *name, int length);
HRESULT parse_sorting(const table *over, const WCHAR *text, sort_key *keys, int most, int *count);
void sort_rows(const table *in, int *order, int count, const sort_key *keys, int key_count);

/* update.c */
/* Writes a row as new, changed or deleted, which `as` tells. `before` are the values the database has. */
HRESULT write_record(recordset *self, record *row, RecordStatusEnum as, const VARIANT *before);
HRESULT read_record(recordset *self, record *row);

/* persist.c */
HRESULT save_recordset(recordset *self, IStream *into);
HRESULT load_recordset(recordset *self, IStream *from);

/* connection.c */
struct connection {
	object base;
	ADOConnectionConstruction construction;
	IConnectionPointContainer points;
	collection errors, properties;
	IDBInitialize *source;
	IUnknown *session;
	WCHAR *text, *provider, *database;
	LONG timeout, connect_timeout, attributes, level;
	IsolationLevelEnum isolation;
	CursorLocationEnum location;
	ConnectModeEnum mode;
	struct sinks *listeners;
};

HRESULT connection_create(IUnknown *outer, REFIID riid, void **out);
/* The connection an object or a connection string stands for; a string opens one. */
HRESULT connection_of(const VARIANT *from, connection **out);
BOOL connection_is_open(const connection *self);
HRESULT connection_open(connection *self, const WCHAR *text, const WCHAR *user, const WCHAR *password);
void connection_quotes(connection *self, WCHAR *prefix, WCHAR *suffix);

/* command.c */
/* Puts a piece behind a value: a text behind a text, bytes behind bytes. */
HRESULT append_piece(VARIANT *into, const VARIANT *piece, BOOL bytes);
HRESULT command_create(IUnknown *outer, REFIID riid, void **out);
HRESULT command_run(object *command, LONG options, LONG most, BOOL no_rows, LONG *affected, IUnknown **rows, execution **from);
connection *command_connection(const object *command);
const WCHAR *command_words(const object *command);
BOOL is_command(IUnknown *what, object **out);
HRESULT parameter_create(IUnknown *outer, REFIID riid, void **out);

/* stream.c, record.c */
HRESULT stream_create(IUnknown *outer, REFIID riid, void **out);
/* Writes a text into one of our streams that holds text; FALSE when it is another. */
BOOL stream_take_text(IStream *into, const WCHAR *text, UINT length);
HRESULT open_file(const WCHAR *path, BOOL write, BOOL replace, IStream **out);
HRESULT record_create(IUnknown *outer, REFIID riid, void **out);

/* event.c */
enum { CONNECTION_EVENTS, RECORDSET_EVENTS };
void sinks_end(struct sinks **self);
HRESULT sinks_point(struct sinks **self, IConnectionPointContainer *owner, int which, REFIID riid, IConnectionPoint **out);
HRESULT sinks_points(struct sinks **self, IConnectionPointContainer *owner, int which, IEnumConnectionPoints **out);
/* Tells the listeners; the arguments are those of the event in order. FALSE when one of them cancelled what is about to happen. */
BOOL tell(struct sinks *self, DISPID event, VARIANT *arguments, int count);
/* What is about to happen; the listeners may change the texts. */
BOOL will_connect(connection *self, BSTR *text, BSTR *user, BSTR *password);
BOOL will_execute(connection *self, BSTR *text, LONG *options, object *command);
BOOL connection_event(connection *self, DISPID event, LONG number, HRESULT status, object *command, recordset *rows);
BOOL recordset_event(recordset *self, DISPID event, EventReasonEnum reason, LONG count, HRESULT status);

#endif
