/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: the Fields of a recordset, which show the values of the row it stands on. */
#include "ado.h"

static void field_end(object *base)
{
	field *const self = (field *)base;
	collection_clear(&self->properties);
	release_memory(self);
}

static const column *column_of(const field *self)
{
	return self->of && self->of->data && self->column < self->of->data->column_count ? self->of->data->columns + self->column : NULL;
}

static const WCHAR *field_called(const object *base)
{
	const column *const of = column_of((const field *)base);
	return of ? of->name : NULL;
}

static const kind field_kind = {"Field", {&IID_Field, &IID_Field20, &IID_Field15, &IID__ADO}, field_end, NULL, -1, field_called};

/* The row the values are of, or why there is none. */
static HRESULT row_of(const recordset *of, record **out)
{
	*out = NULL;
	if (!of || !of->data)
		return fail(adErrObjectNotSet);
	if (!of->open)
		return fail(adErrObjectClosed);
	return (*out = recordset_current(of)) ? S_OK : fail(adErrNoCurrentRecord);
}

HRESULT field_get(recordset *of, int column, VARIANT *out)
{
	record *row;
	HRESULT status;
	VariantInit(out);
	return FAILED(status = row_of(of, &row)) ? status : VariantCopy(out, row->now + column);
}

/* The listeners get the fields that change as an array. */
static BOOL field_event(recordset *of, int column, BOOL before, HRESULT result)
{
	LONG state = FAILED(result) ? adStatusErrorsOccurred : adStatusOK;
	VARIANT arguments[5], *slot;
	SAFEARRAY *fields;
	int used = 0;
	BOOL go_on;
	if (!of->listeners || column >= of->fields.count || !(fields = SafeArrayCreateVector(VT_VARIANT, 0, 1)))
		return TRUE;
	slot = fields->pvData;
	V_VT(slot) = VT_DISPATCH;
	V_DISPATCH(slot) = &of->fields.items[column]->face;
	object_add(of->fields.items[column]);
	V_VT(arguments + used) = VT_I4;
	V_I4(arguments + used++) = 1;
	V_VT(arguments + used) = VT_ARRAY | VT_VARIANT;
	V_ARRAY(arguments + used++) = fields;
	if (!before) {
		V_VT(arguments + used) = VT_DISPATCH;
		V_DISPATCH(arguments + used++) = NULL;
	}
	V_VT(arguments + used) = VT_BYREF | VT_I4;
	V_I4REF(arguments + used++) = &state;
	V_VT(arguments + used) = VT_DISPATCH;
	V_DISPATCH(arguments + used++) = &of->base.face;
	go_on = tell(of->listeners, before ? 9 : 10, arguments, used);
	SafeArrayDestroy(fields);
	return go_on;
}

static HRESULT place_value(recordset *of, int column, VARIANT *fitted)
{
	record *row;
	HRESULT status = row_of(of, &row);
	if (SUCCEEDED(status) && of->lock == adLockReadOnly && !of->fabricated)
		status = fail(adErrFeatureNotAvailable);
	if (SUCCEEDED(status) && !field_event(of, column, TRUE, S_OK))
		status = fail(adErrOperationCancelled);
	if (FAILED(status) || FAILED(status = recordset_begin_edit(of))) {
		VariantClear(fitted);
		return status;
	}
	VariantClear(row->now + column);
	row->now[column] = *fitted;
	field_event(of, column, FALSE, S_OK);
	return S_OK;
}
