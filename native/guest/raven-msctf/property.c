/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Values along the text of a context: how input methods want a part shown, or that it is still being composed. */
#include "document.h"

const GUID composing_property = {0xe12ac060, 0xaf15, 0x11d2, {0xaf, 0xc5, 0x00, 0x10, 0x5a, 0x27, 0x99, 0xb5}};

static property *self_of(ITfProperty *iface) { return OWNER(property, ITfProperty_iface, iface); }

static void drop_run(property *self, ULONG index)
{
	VARIANT value = self->runs[index].value;
	--self->count;
	MoveMemory(self->runs + index, self->runs + index + 1, (self->count - index) * sizeof *self->runs);
	VariantClear(&value);
}

/* Takes the part out of every run, and what is empty then goes away. */
static HRESULT cut(property *self, LONG from, LONG to)
{
	for (ULONG index = 0; index < self->count;) {
		run *const one = &self->runs[index];
		if (one->to <= from || one->from >= to) {
			++index;
		} else if (one->from < from && one->to > to) {
			run *const rest = grow((void **)&self->runs, &self->count, &self->room, sizeof *rest);
			if (!rest)
				return E_OUTOFMEMORY;
			*rest = (run){to, self->runs[index].to, {.vt = VT_EMPTY}};
			copy_value(&rest->value, &self->runs[index].value);
			self->runs[index].to = from;
			++index;
		} else if (one->from < from) {
			one->to = from;
			++index;
		} else if (one->to > to) {
			one->from = to;
			++index;
		} else {
			drop_run(self, index);
		}
	}
	return S_OK;
}

/* Whether the parts being composed are what the property says, which changes with every composition. */
static void refresh(property *self)
{
	if (!IsEqualGUID(&self->name, &composing_property))
		return;
	self->count = 0;
	for (const composition *one = self->owner->compositions; one; one = one->next) {
		run *const place = one->extent->to > one->extent->from ? grow((void **)&self->runs, &self->count, &self->room, sizeof *place) : NULL;
		if (place)
			*place = (run){one->extent->from, one->extent->to, {.vt = VT_I4, .lVal = 1}};
	}
}

/* Only what was replaced loses its value. Text put into the middle of a run parts it. */
void properties_moved(context *self, const TS_TEXTCHANGE *change)
{
	const LONG by = change->acpNewEnd - change->acpOldEnd;
	if (!by && change->acpOldEnd == change->acpStart)
		return;
	for (property *one = self->properties; one; one = one->next) {
		if (IsEqualGUID(&one->name, &composing_property))
			continue;
		cut(one, change->acpStart, change->acpOldEnd);
		for (ULONG index = 0; index < one->count; ++index) {
			run *const part = &one->runs[index];
			if (part->from >= change->acpOldEnd) {
				part->from += by;
				part->to += by;
			}
		}
	}
}

/* The run that covers the whole part; an empty part is where it stands. */
static run *covering(property *self, LONG from, LONG to)
{
	refresh(self);
	for (ULONG index = 0; index < self->count; ++index)
		if (self->runs[index].from <= from && self->runs[index].to >= to && self->runs[index].to > from)
			return &self->runs[index];
	return NULL;
}

static HRESULT value_at(property *self, LONG from, LONG to, VARIANT *out)
{
	const run *const found = covering(self, from, to);
	VariantInit(out);
	return found ? copy_value(out, &found->value) : S_FALSE;
}

/* ---- the interface ---- */
