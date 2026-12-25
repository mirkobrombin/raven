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
