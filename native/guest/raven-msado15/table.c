/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: rows with their columns. They are read from a provider as they are asked for, and kept. */
#include "ado.h"

typedef struct {
	VARIANT value;
	DBSTATUS status;
	DBLENGTH length;
} slot;

enum { ROWS_AT_ONCE = 64 };

table *table_new(void)
{
	table *const self = allocate(sizeof *self);
	if (self) {
		self->references = 1;
		self->whole = TRUE;
	}
	return self;
}

void table_add(table *self) { InterlockedIncrement(&self->references); }

void free_values(VARIANT *values, int count)
{
	int index;
	for (index = 0; values && index < count; ++index)
		VariantClear(values + index);
	release_memory(values);
}

VARIANT *copy_values(const VARIANT *from, int count)
{
	VARIANT *const made = allocate(max(count, 1) * sizeof *made);
	int index;
	for (index = 0; made && index < count; ++index)
		VariantCopy(made + index, (VARIANT *)from + index);
	return made;
}

void table_close(table *self)
{
	if (self->accessors) {
		if (self->accessor)
			IAccessor_ReleaseAccessor(self->accessors, self->accessor, NULL);
		IAccessor_Release(self->accessors);
	}
	if (self->reader)
		IRowset_Release(self->reader);
	if (self->rows)
		IUnknown_Release(self->rows);
	release_memory(self->buffer);
	self->accessors = NULL;
	self->accessor = 0;
	self->reader = NULL;
	self->rows = NULL;
	self->buffer = NULL;
	self->whole = TRUE;
	execution_drop(self->from);
	self->from = NULL;
}

void table_drop(table *self)
{
	int index;
	if (!self || InterlockedDecrement(&self->references))
		return;
	table_close(self);
	for (index = 0; index < self->count; ++index) {
		free_values(self->records[index]->now, self->column_count);
		free_values(self->records[index]->before, self->column_count);
		release_memory(self->records[index]);
	}
	release_memory(self->records);
	for (index = 0; index < self->column_count; ++index) {
		release_memory(self->columns[index].name);
		release_memory(self->columns[index].base_name);
		release_memory(self->columns[index].base_table);
		release_memory(self->columns[index].base_schema);
		release_memory(self->columns[index].base_catalog);
	}
	release_memory(self->columns);
	release_memory(self);
}

HRESULT table_column(table *self, const WCHAR *name, DataTypeEnum type, ADO_LONGPTR size, LONG attributes)
{
	column *const grown = allocate((self->column_count + 1) * sizeof *grown);
	column *made;
	if (!grown)
		return E_OUTOFMEMORY;
	CopyMemory(grown, self->columns, self->column_count * sizeof *grown);
	release_memory(self->columns);
	self->columns = grown;
	made = grown + self->column_count++;
	made->name = copy_text(name ? name : L"");
	made->type = type;
	made->size = size;
	made->attributes = attributes;
	return made->name ? S_OK : E_OUTOFMEMORY;
}

/* A type of OLE DB, told apart by how long the values may be. */
static DataTypeEnum shown_type(DBTYPE type, DBCOLUMNFLAGS flags)
{
	const BOOL fixed = (flags & DBCOLUMNFLAGS_ISFIXEDLENGTH) != 0, is_long = (flags & DBCOLUMNFLAGS_ISLONG) != 0;
	switch (type & ~DBTYPE_BYREF) {
	case DBTYPE_STR:
		return is_long ? adLongVarChar : fixed ? adChar : adVarChar;
	case DBTYPE_WSTR:
		return is_long ? adLongVarWChar : fixed ? adWChar : adVarWChar;
	case DBTYPE_BYTES:
		return is_long ? adLongVarBinary : fixed ? adBinary : adVarBinary;
	}
	return (DataTypeEnum)(type & ~DBTYPE_BYREF);
}

HRESULT table_from_rows(IUnknown *rows, execution *from, LONG most, table **out)
{
	table *const self = table_new();
	IColumnsInfo *describer = NULL;
	DBCOLUMNINFO *infos = NULL;
	DBBINDING *bindings = NULL;
	OLECHAR *texts = NULL;
	DBORDINAL count = 0, index;
	HRESULT status;
	*out = NULL;
	if (!self)
		return E_OUTOFMEMORY;
	self->whole = FALSE;
	self->most = most;
	self->rows = rows;
	IUnknown_AddRef(rows);
	if ((self->from = from))
		execution_add(from);
	if (FAILED(status = IUnknown_QueryInterface(rows, &IID_IRowset, (void **)&self->reader)) ||
		FAILED(status = IUnknown_QueryInterface(rows, &IID_IAccessor, (void **)&self->accessors)) ||
		FAILED(status = IUnknown_QueryInterface(rows, &IID_IColumnsInfo, (void **)&describer)))
		goto done;
	if (FAILED(status = IColumnsInfo_GetColumnInfo(describer, &count, &infos, &texts)))
		goto done;
	bindings = allocate((size_t)max(count, 1) * sizeof *bindings);
	self->buffer = allocate((size_t)max(count, 1) * sizeof(slot));
	if (!bindings || !self->buffer) {
		status = E_OUTOFMEMORY;
		goto done;
	}
	for (index = 0; index < count && SUCCEEDED(status); ++index) {
		const DBCOLUMNINFO *const info = infos + index;
		DBBINDING *const binding = bindings + self->column_count;
		const int place = self->column_count;
		/* The bookmark of the provider is no field. */
		if (!info->iOrdinal)
			continue;
		if (FAILED(status = table_column(self, info->pwszName, shown_type(info->wType, info->dwFlags), (ADO_LONGPTR)info->ulColumnSize, info->dwFlags)))
			break;
		self->columns[place].precision = info->bPrecision;
		self->columns[place].scale = info->bScale;
		if (info->wType == DBTYPE_NUMERIC)
			self->columns[place].size = 19;
		binding->iOrdinal = info->iOrdinal;
		binding->obValue = place * sizeof(slot) + offsetof(slot, value);
		binding->obStatus = place * sizeof(slot) + offsetof(slot, status);
		binding->obLength = place * sizeof(slot) + offsetof(slot, length);
		binding->dwPart = DBPART_VALUE | DBPART_STATUS | DBPART_LENGTH;
		binding->cbMaxLen = sizeof(VARIANT);
		binding->wType = DBTYPE_VARIANT;
	}
	if (SUCCEEDED(status))
		status = IAccessor_CreateAccessor(self->accessors, DBACCESSOR_ROWDATA, self->column_count, bindings, 0, &self->accessor, NULL);
done:
	release_memory(bindings);
	CoTaskMemFree(infos);
	CoTaskMemFree(texts);
	if (describer)
		IColumnsInfo_Release(describer);
	if (FAILED(status)) {
		table_drop(self);
		return status;
	}
	*out = self;
	return S_OK;
}

record *table_append(table *self)
{
	record *const made = allocate(sizeof *made);
	int index;
	if (!made)
		return NULL;
	if (self->count == self->room) {
		const int room = self->room * 2 + 64;
		record **const grown = allocate(room * sizeof *grown);
		if (!grown) {
			release_memory(made);
			return NULL;
		}
		CopyMemory(grown, self->records, self->count * sizeof *grown);
		release_memory(self->records);
		self->records = grown;
		self->room = room;
	}
	if (!(made->now = allocate(max(self->column_count, 1) * sizeof *made->now))) {
		release_memory(made);
		return NULL;
	}
	for (index = 0; index < self->column_count; ++index)
		V_VT(made->now + index) = VT_NULL;
	self->records[self->count++] = made;
	return made;
}

/* Reads some more rows. */
static HRESULT read_more(table *self)
{
	HROW handles[ROWS_AT_ONCE], *given = handles;
	const LONG wanted = self->most ? min(self->most - self->count, ROWS_AT_ONCE) : ROWS_AT_ONCE;
	slot *const slots = (slot *)self->buffer;
	DBCOUNTITEM got = 0, index;
	HRESULT status;
	int each;
	if (wanted <= 0) {
		self->whole = TRUE;
		return S_OK;
	}
	status = IRowset_GetNextRows(self->reader, 0, 0, wanted, &got, &given);
	for (index = 0; index < got; ++index) {
		record *const into = table_append(self);
		HRESULT done;
		if (!into) {
			status = E_OUTOFMEMORY;
			break;
		}
		ZeroMemory(slots, self->column_count * sizeof *slots);
		done = IRowset_GetData(self->reader, given[index], self->accessor, slots);
		for (each = 0; each < self->column_count; ++each)
			if (SUCCEEDED(done) && (slots[each].status == DBSTATUS_S_OK || slots[each].status == DBSTATUS_S_TRUNCATED))
				into->now[each] = slots[each].value;
		into->status = adRecUnmodified;
	}
	if (got)
		IRowset_ReleaseRows(self->reader, got, given, NULL, NULL, NULL);
	if (status == DB_S_ENDOFROWSET || FAILED(status) || !got) {
		self->whole = TRUE;
		return FAILED(status) ? status : S_OK;
	}
	return S_OK;
}

BOOL table_reach(table *self, int index, HRESULT *status)
{
	*status = S_OK;
	while (index >= self->count && !self->whole && SUCCEEDED(*status))
		*status = read_more(self);
	return index < self->count;
}

static int described_place(const DBCOLUMNINFO *infos, DBORDINAL count, const DBID *id)
{
	DBORDINAL index;
	for (index = 0; index < count; ++index)
		if (infos[index].columnid.eKind == id->eKind && IsEqualGUID(&infos[index].columnid.uGuid.guid, &id->uGuid.guid) &&
			infos[index].columnid.uName.ulPropid == id->uName.ulPropid)
			return (int)index;
	return -1;
}

static WCHAR *described_text(const table *from, const record *row, int place)
{
	return place >= 0 && place < from->column_count && V_VT(row->now + place) == VT_BSTR && V_BSTR(row->now + place) && *V_BSTR(row->now + place) ?
		copy_text(V_BSTR(row->now + place)) : NULL;
}
