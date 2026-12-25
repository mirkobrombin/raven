/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: commands of OLE DB with their arguments, and the results they give one after the other. */
#include "ado.h"

/* The arguments of a command lie in one block, a slot for each. */
typedef struct {
	VARIANT value;
	DBSTATUS status;
	DBLENGTH length;
} slot;

struct execution {
	LONG references;
	IMultipleResults *results;
	IUnknown *command;
	slot *slots;
	argument *arguments;
	int count;
};

void execution_add(execution *self) { InterlockedIncrement(&self->references); }

/* What comes out of a procedure is there after its last result. */
static void hand_out(execution *self)
{
	int index;
	for (index = 0; index < self->count; ++index) {
		argument *const each = self->arguments + index;
		if (each->direction == adParamInput || each->direction == adParamUnknown || !each->out)
			continue;
		VariantClear(each->out);
		if (self->slots[index].status == DBSTATUS_S_OK || self->slots[index].status == DBSTATUS_S_TRUNCATED)
			VariantCopy(each->out, &self->slots[index].value);
		else
			V_VT(each->out) = VT_NULL;
	}
}

void execution_drop(execution *self)
{
	int index;
	if (!self || InterlockedDecrement(&self->references))
		return;
	if (self->results)
		IMultipleResults_Release(self->results);
	if (self->command)
		IUnknown_Release(self->command);
	hand_out(self);
	for (index = 0; index < self->count; ++index) {
		VariantClear(&self->slots[index].value);
		if (self->arguments[index].keeper)
			object_drop(self->arguments[index].keeper);
	}
	release_memory(self->slots);
	release_memory(self->arguments);
	release_memory(self);
}

/* Types ADO tells apart by how long their values may be are one type of OLE DB. */
DBTYPE bound_type(DataTypeEnum type)
{
	switch ((int)type) {
	case adVarChar: case adLongVarChar:
		return DBTYPE_STR;
	case adVarWChar: case adLongVarWChar: case adBSTR:
		return DBTYPE_WSTR;
	case adVarBinary: case adLongVarBinary:
		return DBTYPE_BYTES;
	}
	return (DBTYPE)type;
}
