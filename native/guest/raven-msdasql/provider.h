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
