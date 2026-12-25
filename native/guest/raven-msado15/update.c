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
