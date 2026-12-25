/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: changed rows written back to the database as statements of SQL. */
#include "ado.h"

typedef struct {
	const table *from;
	WCHAR *text;
	size_t length, room;
	argument *arguments;
	int count;
	WCHAR prefix[4], suffix[4];
	/* The table the rows are of; the name was taken from the statement when the provider does not tell it. */
	WCHAR *base;
	BOOL told;
	HRESULT status;
} statement;

static void add_text(statement *into, const WCHAR *text)
{
	const size_t length = lstrlenW(text);
	if (into->length + length + 1 > into->room) {
		const size_t room = (into->length + length) * 2 + 256;
		WCHAR *const grown = allocate(room * sizeof *grown);
		if (!grown) {
			into->status = E_OUTOFMEMORY;
			return;
		}
		CopyMemory(grown, into->text, into->length * sizeof *grown);
		release_memory(into->text);
		into->text = grown;
		into->room = room;
	}
	lstrcpyW(into->text + into->length, text);
	into->length += length;
}

static void add_name(statement *into, const WCHAR *name)
{
	add_text(into, into->prefix);
	add_text(into, name);
	add_text(into, into->suffix);
}

static void add_column(statement *into, int column)
{
	const WCHAR *const base = into->from->columns[column].base_name;
	add_name(into, base ? base : into->from->columns[column].name);
}

static void add_table(statement *into)
{
	const column *of = NULL;
	int index;
	for (index = 0; into->told && index < into->from->column_count && !of; ++index)
		if (into->from->columns[index].base_table && !lstrcmpiW(into->from->columns[index].base_table, into->base))
			of = into->from->columns + index;
	if (!into->told) {
		add_text(into, into->base);
		return;
	}
	if (of && of->base_schema) {
		add_name(into, of->base_schema);
		add_text(into, L".");
	}
	add_name(into, into->base);
}

static void add_argument(statement *into, int column, const VARIANT *value)
{
	const struct column_data *const of = into->from->columns + column;
	argument *const each = into->arguments + into->count++;
	each->type = of->type;
	each->direction = adParamInput;
	each->size = of->size;
	each->precision = of->precision;
	each->scale = of->scale;
	each->is_long = (of->attributes & adFldLong) != 0;
	each->value = value;
	if (V_VT(value) == VT_BSTR && (ADO_LONGPTR)SysStringLen(V_BSTR(value)) > each->size)
		each->size = SysStringLen(V_BSTR(value));
}

/* The name behind FROM in a statement about one table. */
static WCHAR *name_in_text(const WCHAR *text)
{
	const WCHAR *from = text ? StrStrIW(text, L"FROM") : NULL;
	WCHAR *made;
	int length = 0;
	WCHAR closing = 0;
	if (!from || from == text)
		return text && !StrChrW(text, ' ') ? copy_text(text) : NULL;
	for (from += 4; *from == ' ' || *from == '\t' || *from == '\r' || *from == '\n'; ++from)
		;
	for (; from[length] && (closing || (from[length] > ' ' && from[length] != ',' && from[length] != ';' && from[length] != ')')); ++length) {
		if (closing ? from[length] == closing : from[length] == '[' || from[length] == '"' || from[length] == '`')
			closing = closing ? 0 : from[length] == '[' ? ']' : from[length];
	}
	if (!length || !(made = allocate((length + 1) * sizeof *made)))
		return NULL;
	CopyMemory(made, from, length * sizeof *made);
	return made;
}

/* Finds the table: the one the property names, or that of the first column that changed. */
static HRESULT begin(statement *into, recordset *of, const record *row, const VARIANT *before)
{
	const table *const data = of->data;
	int index;
	ZeroMemory(into, sizeof *into);
	into->from = data;
	if (!of->active || !connection_is_open(of->active))
		return fail(adErrInvalidConnection);
	table_describe(of->data);
	connection_quotes(of->active, into->prefix, into->suffix);
	for (index = 0; index < of->properties.count; ++index) {
		const WCHAR *const name = of->properties.items[index]->is->called(of->properties.items[index]);
		if (name && !lstrcmpiW(name, L"Unique Table")) {
			ADOProperty *const property = (ADOProperty *)of->properties.items[index];
			VARIANT value;
			if (SUCCEEDED(property->lpVtbl->get_Value(property, &value)) && V_VT(&value) == VT_BSTR && SysStringLen(V_BSTR(&value)))
				into->base = copy_text(V_BSTR(&value));
			VariantClear(&value);
		}
	}
	for (index = 0; index < data->column_count && !into->base; ++index)
		if (data->columns[index].base_table && (!before || compare_values(row->now + index, before + index)))
			into->base = copy_text(data->columns[index].base_table);
	for (index = 0; index < data->column_count && !into->base; ++index)
		if (data->columns[index].base_table)
			into->base = copy_text(data->columns[index].base_table);
	for (index = 0; index < data->column_count; ++index)
		into->told |= data->columns[index].base_table != NULL;
	if (!into->base)
		into->base = name_in_text(of->command ? command_words(of->command) : of->source);
	if (!into->base)
		return fail(adErrFeatureNotAvailable);
	/* Values that are set, and those that find the row. */
	into->arguments = allocate(max(data->column_count, 1) * 2 * sizeof *into->arguments);
	return into->arguments ? S_OK : E_OUTOFMEMORY;
}

static void end(statement *self)
{
	release_memory(self->text);
	release_memory(self->arguments);
	release_memory(self->base);
}

static BOOL is_of_table(const statement *self, int index)
{
	const column *const of = self->from->columns + index;
	return !self->told || (of->base_table && !lstrcmpiW(of->base_table, self->base));
}

static BOOL is_exact(const column *of)
{
	return !(of->attributes & adFldLong) && of->type != adSingle && of->type != adDouble && of->type != adLongVarChar && of->type != adLongVarWChar &&
		of->type != adLongVarBinary;
}

/* A row is found by its key and by the old values of what changed; without a key by all values that compare exactly. */
static BOOL add_condition(statement *into, const record *row, const VARIANT *before)
{
	const table *const from = into->from;
	BOOL keyed = FALSE, first = TRUE;
	int index;
	for (index = 0; index < from->column_count; ++index)
		keyed |= from->columns[index].key && is_of_table(into, index);
	add_text(into, L" WHERE ");
	for (index = 0; index < from->column_count; ++index) {
		const column *const of = from->columns + index;
		const BOOL changed = row && compare_values(row->now + index, before + index);
		if (!is_of_table(into, index) || (!of->key && (!is_exact(of) || (keyed && !changed))))
			continue;
		if (!first)
			add_text(into, L" AND ");
		first = FALSE;
		add_column(into, index);
		if (V_VT(before + index) == VT_NULL) {
			add_text(into, L" IS NULL");
		} else {
			add_text(into, L" = ?");
			add_argument(into, index, before + index);
		}
	}
	return !first;
}

static HRESULT run_statement(statement *self, connection *on, LONG *affected, IUnknown **rows)
{
	const request what = {self->text, self->arguments, self->count, on->timeout, 0, FALSE, !rows, NULL, NULL};
	execution *from = NULL;
	IUnknown *none = NULL;
	HRESULT status;
	if (FAILED(self->status))
		return self->status;
	collection_clear(&on->errors);
	status = run_request(on, &what, affected, rows ? rows : &none, &from);
	if (none)
		IUnknown_Release(none);
	execution_drop(from);
	return status;
}

/* The number the database gave the row that was just added. */
static void read_identity(recordset *of, record *row, int column)
{
	const request what = {L"SELECT @@IDENTITY", NULL, 0, of->active->timeout, 1};
	execution *from = NULL;
	IUnknown *rows = NULL;
	table *found = NULL;
	LONG affected;
	HRESULT status = run_request(of->active, &what, &affected, &rows, &from);
	if (SUCCEEDED(status) && rows && SUCCEEDED(table_from_rows(rows, NULL, 1, &found)) && table_reach(found, 0, &status) && found->column_count &&
		V_VT(found->records[0]->now) != VT_NULL) {
		VARIANT value;
		if (SUCCEEDED(fit_value(of->data->columns + column, found->records[0]->now, &value))) {
			VariantClear(row->now + column);
			row->now[column] = value;
		}
	}
	table_drop(found);
	if (rows)
		IUnknown_Release(rows);
	execution_drop(from);
	/* A database without such a number is no failure. */
	collection_clear(&of->active->errors);
	SetErrorInfo(0, NULL);
}

static BOOL write_insert(statement *into, const record *row)
{
	int index, used = 0;
	add_text(into, L"INSERT INTO ");
	add_table(into);
	for (index = 0; index < into->from->column_count; ++index) {
		/* What was not set is left to the database. */
		if (!is_of_table(into, index) || V_VT(row->now + index) == VT_NULL)
			continue;
		add_text(into, used++ ? L", " : L" (");
		add_column(into, index);
		add_argument(into, index, row->now + index);
	}
	if (!used) {
		add_text(into, L" DEFAULT VALUES");
		return TRUE;
	}
	add_text(into, L") VALUES (");
	for (index = 0; index < used; ++index)
		add_text(into, index ? L", ?" : L"?");
	add_text(into, L")");
	return TRUE;
}

static BOOL write_update(statement *into, const record *row, const VARIANT *before)
{
	int index, used = 0;
	add_text(into, L"UPDATE ");
	add_table(into);
	add_text(into, L" SET ");
	for (index = 0; index < into->from->column_count; ++index) {
		if (!is_of_table(into, index) || !compare_values(row->now + index, before + index))
			continue;
		if (used++)
			add_text(into, L", ");
		add_column(into, index);
		add_text(into, L" = ?");
		add_argument(into, index, row->now + index);
	}
	return used && add_condition(into, row, before);
}

HRESULT write_record(recordset *self, record *row, RecordStatusEnum as, const VARIANT *before)
{
	statement into;
	LONG affected = -1;
	int index;
	BOOL any;
	HRESULT status = begin(&into, self, row, as == adRecModified ? before : NULL);
	if (FAILED(status)) {
		end(&into);
		return status;
	}
	if (as == adRecNew) {
		any = write_insert(&into, row);
	} else if (as == adRecModified) {
		any = write_update(&into, row, before);
	} else {
		add_text(&into, L"DELETE FROM ");
		add_table(&into);
		any = add_condition(&into, NULL, before);
	}
	if (any)
		status = run_statement(&into, self->active, &affected, NULL);
	end(&into);
	if (FAILED(status))
		return status;
	if (any && as != adRecNew && !affected)
		return provider_failed(self->active, fail(DB_E_CONCURRENCYVIOLATION));
	for (index = 0; as == adRecNew && index < self->data->column_count; ++index)
		if (self->data->columns[index].automatic && V_VT(row->now + index) == VT_NULL) {
			read_identity(self, row, index);
			break;
		}
	return S_OK;
}

HRESULT read_record(recordset *self, record *row)
{
	const VARIANT *const before = row->before ? row->before : row->now;
	statement into;
	IUnknown *rows = NULL;
	table *found = NULL;
	LONG affected = -1;
	HRESULT status = begin(&into, self, row, NULL);
	int index, used = 0;
	if (SUCCEEDED(status)) {
		add_text(&into, L"SELECT ");
		for (index = 0; index < self->data->column_count; ++index) {
			if (!is_of_table(&into, index))
				continue;
			if (used++)
				add_text(&into, L", ");
			add_column(&into, index);
		}
		add_text(&into, L" FROM ");
		add_table(&into);
		status = used && add_condition(&into, NULL, before) ? run_statement(&into, self->active, &affected, &rows) : fail(adErrFeatureNotAvailable);
	}
	if (SUCCEEDED(status) && rows && SUCCEEDED(status = table_from_rows(rows, NULL, 1, &found))) {
		if (table_reach(found, 0, &status)) {
			VARIANT *const values = copy_values(before, self->data->column_count);
			for (index = used = 0; values && index < self->data->column_count; ++index)
				if (is_of_table(&into, index)) {
					VariantClear(values + index);
					VariantCopy(values + index, found->records[0]->now + used++);
				}
			if (values) {
				free_values(row->now, self->data->column_count);
				free_values(row->before, self->data->column_count);
				row->now = values;
				row->before = NULL;
				row->status = adRecUnmodified;
			} else {
				status = E_OUTOFMEMORY;
			}
		} else if (SUCCEEDED(status)) {
			row->status = adRecDBDeleted;
			status = provider_failed(self->active, fail(DB_E_CONCURRENCYVIOLATION));
		}
		table_drop(found);
	}
	if (rows)
		IUnknown_Release(rows);
	end(&into);
	return status;
}
