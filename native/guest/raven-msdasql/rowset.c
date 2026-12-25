/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msdasql component: rowsets. The rows come one after the other from a statement, each kept as long as the consumer holds it, or they
 * were made in memory and can be read again. */
#include "provider.h"

typedef struct {
	DBLENGTH length;
	void *data;
	BOOL null;
} value;

typedef struct {
	LONG references;
	value values[1];
} row;

struct rowset {
	IRowset rows;
	IRowsetInfo info;
	IAccessor accessors;
	IColumnsInfo columns_info;
	IColumnsRowset columns_rowset;
	IConvertType converts;
	ISupportErrorInfo support;
	LONG references;
	CRITICAL_SECTION lock;
	session *owner;
	IUnknown *maker;
	statement *from;
	column *columns;
	int column_count;
	accessor_list bindings;
	bag values;
	/* The rows by their handles, which begin at 1. A rowset in memory keeps all of its own. */
	row **held;
	int held_count, held_room, next;
	LONG read, most;
	BOOL ended;
};

HRESULT rowset_query(rowset *self, REFIID riid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IRowset) ? (void *)&self->rows :
		IsEqualGUID(riid, &IID_IRowsetInfo) ? (void *)&self->info : IsEqualGUID(riid, &IID_IAccessor) ? (void *)&self->accessors :
		IsEqualGUID(riid, &IID_IColumnsInfo) ? (void *)&self->columns_info : IsEqualGUID(riid, &IID_IColumnsRowset) ? (void *)&self->columns_rowset :
		IsEqualGUID(riid, &IID_IConvertType) ? (void *)&self->converts : IsEqualGUID(riid, &IID_ISupportErrorInfo) ? (void *)&self->support : NULL;
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&self->references);
	return S_OK;
}

static ULONG rowset_add(rowset *self) { return InterlockedIncrement(&self->references); }

static void free_row(const rowset *self, row *which)
{
	int index;
	for (index = 0; which && index < self->column_count; ++index)
		release_memory(which->values[index].data);
	release_memory(which);
}

ULONG rowset_drop(rowset *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	int index;
	if (left)
		return left;
	for (index = 0; index < self->held_count; ++index)
		free_row(self, self->held[index]);
	release_memory(self->held);
	accessor_clear(&self->bindings);
	statement_drop(self->from);
	free_columns(self->columns, self->column_count);
	bag_end(&self->values);
	if (self->maker)
		IUnknown_Release(self->maker);
	session_drop(self->owner);
	DeleteCriticalSection(&self->lock);
	release_memory(self);
	InterlockedDecrement(&objects);
	return 0;
}

FACE(rowset, rows, IRowset)
FACE(rowset, info, IRowsetInfo)
FACE(rowset, accessors, IAccessor)
FACE(rowset, columns_info, IColumnsInfo)
FACE(rowset, columns_rowset, IColumnsRowset)
FACE(rowset, converts, IConvertType)
FACE(rowset, support, ISupportErrorInfo)

/* reading */
