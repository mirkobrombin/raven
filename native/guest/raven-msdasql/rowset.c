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

/* The whole of a value of any length, piece by piece. */
static SQLRETURN read_long(SQLHSTMT from, SQLUSMALLINT place, SQLSMALLINT type, value *out)
{
	const size_t end = type == SQL_C_WCHAR ? sizeof(WCHAR) : 0;
	size_t room = 256, used = 0;
	BYTE *made = allocate(room);
	while (made) {
		SQLLEN length = 0;
		const SQLRETURN result = SQLGetData(from, place, type, made + used, (SQLLEN)(room - used), &length);
		if (result == SQL_NO_DATA)
			break;
		if (!SQL_SUCCEEDED(result) || length == SQL_NULL_DATA) {
			release_memory(made);
			out->null = length == SQL_NULL_DATA;
			return result;
		}
		if (length != SQL_NO_TOTAL && (size_t)length + end <= room - used) {
			used += (size_t)length;
			break;
		}
		{
			/* The rest follows. A driver that does not know how much gets twice the room. */
			const size_t got = room - used - end, wanted = length == SQL_NO_TOTAL ? 2 * room : used + (size_t)length + end;
			BYTE *const grown = allocate(max(wanted, room + 64));
			used += got;
			if (grown)
				CopyMemory(grown, made, used);
			release_memory(made);
			made = grown;
			room = max(wanted, room + 64);
		}
	}
	if (!made)
		return SQL_ERROR;
	out->data = made;
	out->length = used;
	return SQL_SUCCESS;
}

static SQLRETURN read_value(const rowset *self, int index, value *out)
{
	const column *const which = self->columns + index;
	const SQLUSMALLINT place = (SQLUSMALLINT)(index + 1);
	SQLSMALLINT c_type, sql_type;
	SQLRETURN result;
	SQLLEN length = 0;
	BYTE data[64] = {0};
	sql_of_type(which->type, &c_type, &sql_type);
	if (c_type == SQL_C_BINARY)
		return read_long(self->from->handle, place, c_type, out);
	if (c_type == SQL_C_WCHAR) {
		value text = {0};
		result = read_long(self->from->handle, place, c_type, &text);
		if (which->type != DBTYPE_NUMERIC || !text.data) {
			*out = text;
			return result;
		}
		out->data = allocate(sizeof(DB_NUMERIC));
		out->length = sizeof(DB_NUMERIC);
		if (out->data) {
			const DBBINDING wanted = {.dwPart = DBPART_VALUE | DBPART_STATUS, .obStatus = sizeof(DB_NUMERIC) + 1, .cbMaxLen = sizeof(DB_NUMERIC),
				.wType = DBTYPE_NUMERIC, .bPrecision = which->precision, .bScale = which->scale};
			const DBSTATUS status = bind_value(&wanted, data, DBTYPE_WSTR, text.data, text.length, FALSE);
			CopyMemory(out->data, data, sizeof(DB_NUMERIC));
			if (status != DBSTATUS_S_OK && status != DBSTATUS_S_TRUNCATED)
				out->null = TRUE;
		}
		release_memory(text.data);
		return out->data ? SQL_SUCCESS : SQL_ERROR;
	}
	result = SQLGetData(self->from->handle, place, c_type, data, sizeof data, &length);
	if (!SQL_SUCCEEDED(result) || length == SQL_NULL_DATA) {
		out->null = length == SQL_NULL_DATA;
		return result;
	}
	if (which->type == DBTYPE_BOOL)
		*(VARIANT_BOOL *)data = *data ? VARIANT_TRUE : VARIANT_FALSE;
	out->length = which->size;
	if (!(out->data = allocate((size_t)which->size)))
		return SQL_ERROR;
	CopyMemory(out->data, data, (size_t)which->size);
	return SQL_SUCCESS;
}

static row *new_row(const rowset *self)
{
	return allocate(FIELD_OFFSET(row, values) + max(self->column_count, 1) * sizeof(value));
}

/* Finds a place for a row; handles of rows that were let go are used again. */
static int place_row(rowset *self, row *which)
{
	int index;
	for (index = 0; self->from && index < self->held_count; ++index)
		if (!self->held[index]) {
			self->held[index] = which;
			return index;
		}
	if (self->held_count == self->held_room) {
		const int room = self->held_room * 2 + 16;
		row **const grown = allocate(room * sizeof *grown);
		if (!grown)
			return -1;
		CopyMemory(grown, self->held, self->held_count * sizeof *grown);
		release_memory(self->held);
		self->held = grown;
		self->held_room = room;
	}
	self->held[self->held_count] = which;
	return self->held_count++;
}

/* The next row of the statement: S_OK with its handle, or DB_S_ENDOFROWSET. */
static HRESULT fetch_row(rowset *self, HROW *out, BOOL skipped)
{
	SQLRETURN result;
	row *made;
	int index;
	if (self->ended || (self->most && self->read >= self->most))
		return DB_S_ENDOFROWSET;
	result = SQLFetch(self->from->handle);
	if (result == SQL_NO_DATA) {
		self->ended = TRUE;
		return DB_S_ENDOFROWSET;
	}
	if (!SQL_SUCCEEDED(result))
		return fail(SQL_HANDLE_STMT, self->from->handle, &IID_IRowset);
	++self->read;
	if (skipped)
		return S_OK;
	if (!(made = new_row(self)))
		return E_OUTOFMEMORY;
	made->references = 1;
	for (index = 0; index < self->column_count; ++index)
		if (!SQL_SUCCEEDED(read_value(self, index, made->values + index)) && !made->values[index].null) {
			const HRESULT status = fail(SQL_HANDLE_STMT, self->from->handle, &IID_IRowset);
			free_row(self, made);
			return status;
		}
	if ((index = place_row(self, made)) < 0) {
		free_row(self, made);
		return E_OUTOFMEMORY;
	}
	*out = index + 1;
	return S_OK;
}

static row *find_row(const rowset *self, HROW handle)
{
	row *const found = handle && handle <= (HROW)self->held_count ? self->held[handle - 1] : NULL;
	return found && found->references ? found : NULL;
}

static HRESULT WINAPI rows_AddRefRows(IRowset *face, DBCOUNTITEM count, const HROW *handles, DBREFCOUNT *counts, DBROWSTATUS *states)
{
	rowset *const self = CONTAINING_RECORD(face, rowset, rows);
	DBCOUNTITEM index, good = 0;
	if (count && !handles)
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	for (index = 0; index < count; ++index) {
		row *const found = find_row(self, handles[index]);
		if (found)
			++found->references;
		good += found != NULL;
		if (counts)
			counts[index] = found ? found->references : 0;
		if (states)
			states[index] = found ? DBROWSTATUS_S_OK : DBROWSTATUS_E_INVALID;
	}
	LeaveCriticalSection(&self->lock);
	return good == count ? S_OK : good ? DB_S_ERRORSOCCURRED : DB_E_ERRORSOCCURRED;
}

static HRESULT WINAPI rows_GetData(IRowset *face, HROW handle, HACCESSOR which, void *data)
{
	rowset *const self = CONTAINING_RECORD(face, rowset, rows);
	const accessor *const wanted = accessor_find(&self->bindings, which);
	const row *const from = find_row(self, handle);
	DBCOUNTITEM index, good = 0;
	if (!wanted)
		return DB_E_BADACCESSORHANDLE;
	if (!(wanted->flags & DBACCESSOR_ROWDATA))
		return DB_E_BADACCESSORTYPE;
	if (!from)
		return DB_E_BADROWHANDLE;
	if (!data && wanted->count)
		return E_INVALIDARG;
	for (index = 0; index < wanted->count; ++index) {
		const DBBINDING *const binding = wanted->bindings + index;
		DBSTATUS status;
		if (!binding->iOrdinal || binding->iOrdinal > (DBORDINAL)self->column_count) {
			status = bind_status(binding, data, DBSTATUS_E_UNAVAILABLE);
		} else {
			const column *const own = self->columns + binding->iOrdinal - 1;
			const value *const found = from->values + binding->iOrdinal - 1;
			/* Texts are kept in UTF-16 whatever the column says of itself. */
			status = bind_value(binding, data, own->type == DBTYPE_STR ? DBTYPE_WSTR : own->type, found->data, found->length, found->null || !found->data);
		}
		good += status == DBSTATUS_S_OK || status == DBSTATUS_S_ISNULL || status == DBSTATUS_S_TRUNCATED;
	}
	return good == wanted->count ? S_OK : good ? DB_S_ERRORSOCCURRED : DB_E_ERRORSOCCURRED;
}

static HRESULT WINAPI rows_GetNextRows(IRowset *face, HCHAPTER chapter, DBROWOFFSET offset, DBROWCOUNT count, DBCOUNTITEM *obtained, HROW **out)
{
	rowset *const self = CONTAINING_RECORD(face, rowset, rows);
	const BOOL own = out && !*out;
	HRESULT status = S_OK;
	DBROWCOUNT got = 0;
	if (!obtained || !out)
		return E_INVALIDARG;
	*obtained = 0;
	if (count < 0)
		return DB_E_CANTFETCHBACKWARDS;
	if (offset < 0)
		return DB_E_CANTSCROLLBACKWARDS;
	if (!count && !offset)
		return S_OK;
	if (own && count && !(*out = CoTaskMemAlloc((SIZE_T)count * sizeof **out)))
		return E_OUTOFMEMORY;
	EnterCriticalSection(&self->lock);
	if (self->from) {
		HROW unused;
		while (offset-- && status == S_OK)
			status = fetch_row(self, &unused, TRUE);
		while (got < count && status == S_OK)
			if ((status = fetch_row(self, *out + got, FALSE)) == S_OK)
				++got;
	} else {
		self->next += (int)min(offset, (DBROWOFFSET)(self->held_count - self->next));
		while (got < count && self->next < self->held_count) {
			++self->held[self->next]->references;
			(*out)[got++] = ++self->next;
		}
		status = got < count ? DB_S_ENDOFROWSET : S_OK;
	}
	LeaveCriticalSection(&self->lock);
	*obtained = got;
	if (own && !got) {
		CoTaskMemFree(*out);
		*out = NULL;
	}
	return status;
}

static HRESULT WINAPI rows_ReleaseRows(IRowset *face, DBCOUNTITEM count, const HROW *handles, DBROWOPTIONS *options, DBREFCOUNT *counts, DBROWSTATUS *states)
{
	rowset *const self = CONTAINING_RECORD(face, rowset, rows);
	DBCOUNTITEM index, good = 0;
	if (count && !handles)
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	for (index = 0; index < count; ++index) {
		row *const found = find_row(self, handles[index]);
		const LONG left = found ? --found->references : 0;
		if (found && !left && self->from) {
			free_row(self, found);
			self->held[handles[index] - 1] = NULL;
		}
		good += found != NULL;
		if (counts)
			counts[index] = left;
		if (states)
			states[index] = found ? DBROWSTATUS_S_OK : DBROWSTATUS_E_INVALID;
	}
	LeaveCriticalSection(&self->lock);
	return good == count ? S_OK : good ? DB_S_ERRORSOCCURRED : DB_E_ERRORSOCCURRED;
}
