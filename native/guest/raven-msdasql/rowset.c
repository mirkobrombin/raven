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

/* A statement goes forward only; running it again is up to its command. */
static HRESULT WINAPI rows_RestartPosition(IRowset *face, HCHAPTER chapter)
{
	rowset *const self = CONTAINING_RECORD(face, rowset, rows);
	HRESULT status = S_OK;
	EnterCriticalSection(&self->lock);
	if (!self->from) {
		self->next = 0;
	} else if (self->read || self->ended) {
		/* The driver reads forward only, so the rows come from the command once more. */
		status = statement_again(self->from, &IID_IRowset);
		if (SUCCEEDED(status)) {
			self->read = 0;
			self->ended = FALSE;
		}
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static IRowsetVtbl rows_methods = {rows_QueryInterface, rows_AddRef, rows_Release, rows_AddRefRows, rows_GetData, rows_GetNextRows, rows_ReleaseRows,
	rows_RestartPosition};

static HRESULT WINAPI info_GetProperties(IRowsetInfo *face, const ULONG count, const DBPROPIDSET *sets, ULONG *out_count, DBPROPSET **out)
{
	return bag_get(&CONTAINING_RECORD(face, rowset, info)->values, count, sets, out_count, out, NULL, NULL);
}

static HRESULT WINAPI info_GetReferencedRowset(IRowsetInfo *face, DBORDINAL ordinal, REFIID riid, IUnknown **out)
{
	if (out)
		*out = NULL;
	return !out ? E_INVALIDARG : DB_E_NOTAREFERENCECOLUMN;
}

/* The command that made the rowset, or the session that opened it. */
static HRESULT WINAPI info_GetSpecification(IRowsetInfo *face, REFIID riid, IUnknown **out)
{
	rowset *const self = CONTAINING_RECORD(face, rowset, info);
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return self->maker ? IUnknown_QueryInterface(self->maker, riid, (void **)out) : session_query(self->owner, riid, (void **)out);
}

static IRowsetInfoVtbl info_methods = {info_QueryInterface, info_AddRef, info_Release, info_GetProperties, info_GetReferencedRowset, info_GetSpecification};

static HRESULT WINAPI accessors_AddRefAccessor(IAccessor *face, HACCESSOR handle, DBREFCOUNT *count)
{
	return accessor_add(&CONTAINING_RECORD(face, rowset, accessors)->bindings, handle, count);
}

static HRESULT WINAPI accessors_CreateAccessor(IAccessor *face, DBACCESSORFLAGS flags, DBCOUNTITEM count, const DBBINDING *bindings, DBLENGTH size,
	HACCESSOR *out, DBBINDSTATUS *states)
{
	return accessor_make(&CONTAINING_RECORD(face, rowset, accessors)->bindings, flags, count, bindings, out, states);
}

static HRESULT WINAPI accessors_GetBindings(IAccessor *face, HACCESSOR handle, DBACCESSORFLAGS *flags, DBCOUNTITEM *count, DBBINDING **out)
{
	return accessor_bindings(&CONTAINING_RECORD(face, rowset, accessors)->bindings, handle, flags, count, out);
}

static HRESULT WINAPI accessors_ReleaseAccessor(IAccessor *face, HACCESSOR handle, DBREFCOUNT *count)
{
	return accessor_release(&CONTAINING_RECORD(face, rowset, accessors)->bindings, handle, count);
}

static IAccessorVtbl accessors_methods = {accessors_QueryInterface, accessors_AddRef, accessors_Release, accessors_AddRefAccessor, accessors_CreateAccessor,
	accessors_GetBindings, accessors_ReleaseAccessor};

static HRESULT WINAPI columns_info_GetColumnInfo(IColumnsInfo *face, DBORDINAL *count, DBCOLUMNINFO **out, OLECHAR **texts)
{
	const rowset *const self = CONTAINING_RECORD(face, rowset, columns_info);
	return column_info(self->columns, self->column_count, count, out, texts);
}

static HRESULT WINAPI columns_info_MapColumnIDs(IColumnsInfo *face, DBORDINAL count, const DBID *ids, DBORDINAL *out)
{
	const rowset *const self = CONTAINING_RECORD(face, rowset, columns_info);
	return map_columns(self->columns, self->column_count, count, ids, out);
}

static IColumnsInfoVtbl columns_info_methods = {columns_info_QueryInterface, columns_info_AddRef, columns_info_Release, columns_info_GetColumnInfo,
	columns_info_MapColumnIDs};

static HRESULT WINAPI converts_CanConvert(IConvertType *face, DBTYPE from, DBTYPE to, DBCONVERTFLAGS flags) { return can_convert(from, to); }

static IConvertTypeVtbl converts_methods = {converts_QueryInterface, converts_AddRef, converts_Release, converts_CanConvert};

static HRESULT WINAPI support_Interface(ISupportErrorInfo *face, REFIID riid) { return S_OK; }

static ISupportErrorInfoVtbl support_methods = {support_QueryInterface, support_AddRef, support_Release, support_Interface};

/* columns as rows: where each comes from, and which of them tell a row from the others */

static const struct {
	const DBID *id;
	const WCHAR *name;
	DBTYPE type;
} described[] = {
	{&DBCOLUMN_IDNAME, L"DBCOLUMN_IDNAME", DBTYPE_WSTR}, {&DBCOLUMN_NAME, L"DBCOLUMN_NAME", DBTYPE_WSTR}, {&DBCOLUMN_NUMBER, L"DBCOLUMN_NUMBER", DBTYPE_UI4},
	{&DBCOLUMN_TYPE, L"DBCOLUMN_TYPE", DBTYPE_UI2}, {&DBCOLUMN_COLUMNSIZE, L"DBCOLUMN_COLUMNSIZE", DBTYPE_UI4},
	{&DBCOLUMN_PRECISION, L"DBCOLUMN_PRECISION", DBTYPE_UI2}, {&DBCOLUMN_SCALE, L"DBCOLUMN_SCALE", DBTYPE_I2},
	{&DBCOLUMN_FLAGS, L"DBCOLUMN_FLAGS", DBTYPE_UI4}, {&DBCOLUMN_BASECATALOGNAME, L"DBCOLUMN_BASECATALOGNAME", DBTYPE_WSTR},
	{&DBCOLUMN_BASECOLUMNNAME, L"DBCOLUMN_BASECOLUMNNAME", DBTYPE_WSTR}, {&DBCOLUMN_BASESCHEMANAME, L"DBCOLUMN_BASESCHEMANAME", DBTYPE_WSTR},
	{&DBCOLUMN_BASETABLENAME, L"DBCOLUMN_BASETABLENAME", DBTYPE_WSTR}, {&DBCOLUMN_ISAUTOINCREMENT, L"DBCOLUMN_ISAUTOINCREMENT", DBTYPE_BOOL},
	{&DBCOLUMN_KEYCOLUMN, L"DBCOLUMN_KEYCOLUMN", DBTYPE_BOOL},
};
enum { NEEDED_DESCRIPTIONS = 8 };

/* Marks the columns of the primary key of each table the rows come from. */
static void find_keys(rowset *self)
{
	int index, other;
	for (index = 0; index < self->column_count; ++index) {
		const column *const from = self->columns + index;
		WCHAR name[260];
		SQLLEN length = 0;
		SQLHSTMT keys;
		BOOL seen = FALSE;
		for (other = 0; other < index && !seen; ++other)
			seen = self->columns[other].base_table && from->base_table && !lstrcmpW(self->columns[other].base_table, from->base_table);
		if (!from->base_table || seen || !SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_STMT, self->owner->owner->connection, &keys)))
			continue;
		if (SQL_SUCCEEDED(SQLPrimaryKeysW(keys, from->base_catalog, SQL_NTS, from->base_schema, SQL_NTS, from->base_table, SQL_NTS)))
			while (SQL_SUCCEEDED(SQLFetch(keys)))
				if (SQL_SUCCEEDED(SQLGetData(keys, 4, SQL_C_WCHAR, name, sizeof name, &length)) && length > 0)
					for (other = 0; other < self->column_count; ++other) {
						column *const each = self->columns + other;
						if (each->base_table && !lstrcmpW(each->base_table, from->base_table) &&
							!lstrcmpiW(each->base_name ? each->base_name : each->name, name))
							each->key = TRUE;
					}
		SQLFreeHandle(SQL_HANDLE_STMT, keys);
	}
}

static HRESULT WINAPI columns_rowset_GetAvailableColumns(IColumnsRowset *face, DBORDINAL *count, DBID **out)
{
	int index;
	if (!count || !out)
		return E_INVALIDARG;
	*count = 0;
	if (!(*out = CoTaskMemAlloc((ARRAYSIZE(described) - NEEDED_DESCRIPTIONS) * sizeof **out)))
		return E_OUTOFMEMORY;
	for (index = NEEDED_DESCRIPTIONS; index < (int)ARRAYSIZE(described); ++index)
		(*out)[index - NEEDED_DESCRIPTIONS] = *described[index].id;
	*count = ARRAYSIZE(described) - NEEDED_DESCRIPTIONS;
	return S_OK;
}

/* All that is known comes at once, whether the consumer names it or not. */
static HRESULT WINAPI columns_rowset_GetColumnsRowset(IColumnsRowset *face, IUnknown *outer, DBORDINAL count, const DBID *ids, REFIID riid, ULONG set_count,
	DBPROPSET *sets, IUnknown **out)
{
	rowset *const self = CONTAINING_RECORD(face, rowset, columns_rowset);
	const int amount = ARRAYSIZE(described);
	column *const columns = allocate(amount * sizeof *columns);
	rowset *made;
	HRESULT status;
	int index;
	if (!out) {
		release_memory(columns);
		return E_INVALIDARG;
	}
	*out = NULL;
	if (outer || !columns) {
		release_memory(columns);
		return outer ? DB_E_NOAGGREGATION : E_OUTOFMEMORY;
	}
	for (index = 0; index < amount; ++index) {
		const DBTYPE type = described[index].type;
		columns[index].name = copy_text(described[index].name);
		columns[index].type = type;
		columns[index].id = described[index].id;
		columns[index].size = type == DBTYPE_WSTR ? 128 : type == DBTYPE_UI4 ? 4 : 2;
		columns[index].precision = type == DBTYPE_UI4 ? 10 : type == DBTYPE_WSTR || type == DBTYPE_BOOL ? 0xff : 5;
		columns[index].scale = 0xff;
		columns[index].flags = DBCOLUMNFLAGS_ISNULLABLE | DBCOLUMNFLAGS_MAYBENULL | (type == DBTYPE_WSTR ? 0 : DBCOLUMNFLAGS_ISFIXEDLENGTH);
	}
	if (FAILED(status = create_rowset(self->owner, NULL, NULL, columns, amount, NULL, &made)))
		return status;
	find_keys(self);
	for (index = 0; index < self->column_count && SUCCEEDED(status); ++index) {
		const column *const from = self->columns + index;
		const cell cells[] = {
			{DBTYPE_WSTR, from->name, 0, !from->name}, {DBTYPE_WSTR, from->name, 0, !from->name}, {DBTYPE_UI4, NULL, index + 1, FALSE},
			{DBTYPE_UI2, NULL, from->type, FALSE}, {DBTYPE_UI4, NULL, (LONG)from->size, FALSE}, {DBTYPE_UI2, NULL, from->precision, from->precision == 0xff},
			{DBTYPE_I2, NULL, from->scale, from->scale == 0xff}, {DBTYPE_UI4, NULL, (LONG)from->flags, FALSE},
			{DBTYPE_WSTR, from->base_catalog, 0, !from->base_catalog}, {DBTYPE_WSTR, from->base_name, 0, !from->base_name},
			{DBTYPE_WSTR, from->base_schema, 0, !from->base_schema}, {DBTYPE_WSTR, from->base_table, 0, !from->base_table},
			{DBTYPE_BOOL, NULL, from->automatic, FALSE}, {DBTYPE_BOOL, NULL, from->key, FALSE},
		};
		status = rowset_append(made, cells);
	}
	if (SUCCEEDED(status))
		status = rowset_query(made, riid, (void **)out);
	rowset_drop(made);
	return status;
}

static IColumnsRowsetVtbl columns_rowset_methods = {columns_rowset_QueryInterface, columns_rowset_AddRef, columns_rowset_Release,
	columns_rowset_GetAvailableColumns, columns_rowset_GetColumnsRowset};

/* making */

HRESULT create_rowset(session *owner, IUnknown *maker, statement *from, column *columns, int count, const bag *values, rowset **out)
{
	rowset *const self = allocate(sizeof *self);
	HRESULT status;
	int index;
	*out = NULL;
	if (!self) {
		free_columns(columns, count);
		return E_OUTOFMEMORY;
	}
	self->rows.lpVtbl = &rows_methods;
	self->info.lpVtbl = &info_methods;
	self->accessors.lpVtbl = &accessors_methods;
	self->columns_info.lpVtbl = &columns_info_methods;
	self->columns_rowset.lpVtbl = &columns_rowset_methods;
	self->converts.lpVtbl = &converts_methods;
	self->support.lpVtbl = &support_methods;
	self->references = 1;
	InitializeCriticalSection(&self->lock);
	InterlockedIncrement(&objects);
	self->columns = columns;
	self->column_count = count;
	self->owner = owner;
	session_add(owner);
	if ((self->maker = maker))
		IUnknown_AddRef(maker);
	if ((self->from = from))
		statement_add(from);
	status = bag_start(&self->values, rowset_properties, rowset_property_count);
	for (index = 0; SUCCEEDED(status) && values && index < rowset_property_count; ++index)
		VariantCopy(self->values.values + index, values->values + index);
	if (FAILED(status)) {
		rowset_drop(self);
		return status;
	}
	self->most = bag_number(&self->values, &DBPROPSET_ROWSET, DBPROP_MAXROWS, 0);
	*out = self;
	return S_OK;
}

HRESULT rowset_append(rowset *self, const cell *cells)
{
	row *const made = new_row(self);
	int index;
	if (!made)
		return E_OUTOFMEMORY;
	for (index = 0; index < self->column_count; ++index) {
		value *const into = made->values + index;
		const cell *const from = cells + index;
		const VARIANT_BOOL truth = from->number ? VARIANT_TRUE : VARIANT_FALSE;
		if ((into->null = from->null || (from->type == DBTYPE_WSTR && !from->text)))
			continue;
		into->length = from->type == DBTYPE_WSTR ? lstrlenW(from->text) * sizeof(WCHAR) : self->columns[index].size;
		if (!(into->data = allocate((size_t)into->length + sizeof(LONG)))) {
			free_row(self, made);
			return E_OUTOFMEMORY;
		}
		CopyMemory(into->data, from->type == DBTYPE_WSTR ? (const void *)from->text : from->type == DBTYPE_BOOL ? (const void *)&truth :
			(const void *)&from->number, (size_t)into->length);
	}
	if (place_row(self, made) < 0) {
		free_row(self, made);
		return E_OUTOFMEMORY;
	}
	return S_OK;
}

/* The result a statement stands at, or nothing when it has no rows. */
HRESULT statement_rowset(session *owner, IUnknown *maker, statement *from, const bag *values, REFIID riid, IUnknown **out)
{
	column *columns;
	rowset *made;
	int count;
	HRESULT status = read_columns(from, &columns, &count);
	*out = NULL;
	if (FAILED(status) || !count)
		return status;
	if (FAILED(status = create_rowset(owner, maker, from, columns, count, values, &made)))
		return status;
	status = rowset_query(made, riid, (void **)out);
	rowset_drop(made);
	return status;
}
