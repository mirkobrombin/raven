/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: the Record. It stands for one row of a recordset; those of documents on the net are of providers there are none of. */
#include "ado.h"

typedef struct {
	object base;
	collection properties;
	connection *active;
	recordset *from;
	WCHAR *source;
	ConnectModeEnum mode;
} single;

static void single_end(object *base)
{
	single *const self = (single *)base;
	collection_clear(&self->properties);
	if (self->from)
		object_drop(self->from);
	if (self->active)
		object_drop(self->active);
	release_memory(self->source);
	release_memory(self);
}

static const kind single_kind = {"Record", {&IID__Record, &IID__ADO}, single_end, NULL, 0};

static HRESULT give_number(LONG number, LONG *out)
{
	if (!out)
		return E_POINTER;
	*out = number;
	return S_OK;
}

static HRESULT WINAPI single_get_Properties(_ADORecord *face, ADOProperties **out)
{
	single *const self = (single *)face;
	if (!out)
		return E_POINTER;
	object_add(&self->properties);
	*out = (ADOProperties *)&self->properties;
	return S_OK;
}

static HRESULT WINAPI single_get_ActiveConnection(_ADORecord *face, VARIANT *out)
{
	single *const self = (single *)face;
	if (!out)
		return E_POINTER;
	V_VT(out) = VT_DISPATCH;
	if ((V_DISPATCH(out) = (IDispatch *)self->active))
		object_add(self->active);
	return S_OK;
}

static HRESULT set_active(single *self, const VARIANT *from)
{
	connection *known = NULL;
	HRESULT status;
	if (self->from)
		return fail(adErrObjectOpen);
	if (!is_missing(from) && FAILED(status = connection_of(from, &known)))
		return status;
	if (self->active)
		object_drop(self->active);
	self->active = known;
	return S_OK;
}

static HRESULT WINAPI single_put_ActiveConnection(_ADORecord *face, BSTR text)
{
	VARIANT from;
	V_VT(&from) = VT_BSTR;
	V_BSTR(&from) = text;
	return set_active((single *)face, &from);
}

static HRESULT WINAPI single_putref_ActiveConnection(_ADORecord *face, _ADOConnection *what)
{
	VARIANT from;
	V_VT(&from) = VT_DISPATCH;
	V_DISPATCH(&from) = (IDispatch *)what;
	return set_active((single *)face, &from);
}

static HRESULT WINAPI single_get_State(_ADORecord *face, ObjectStateEnum *out)
{
	return give_number(((single *)face)->from ? adStateOpen : adStateClosed, (LONG *)out);
}

static HRESULT WINAPI single_get_Source(_ADORecord *face, VARIANT *out)
{
	single *const self = (single *)face;
	if (!out)
		return E_POINTER;
	if (self->from) {
		object_add(self->from);
		V_VT(out) = VT_DISPATCH;
		V_DISPATCH(out) = &self->from->base.face;
		return S_OK;
	}
	V_VT(out) = VT_BSTR;
	return (V_BSTR(out) = text_of(self->source)) ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI single_put_Source(_ADORecord *face, BSTR source)
{
	single *const self = (single *)face;
	if (self->from)
		return fail(adErrObjectOpen);
	release_memory(self->source);
	return (self->source = copy_text(source ? source : L"")) ? S_OK : E_OUTOFMEMORY;
}

static HRESULT take_recordset(single *self, IUnknown *what)
{
	recordset *known;
	if (self->from)
		return fail(adErrObjectOpen);
	if (!is_recordset(what, &known))
		return fail(adErrInvalidArgument);
	if (!recordset_current(known)) {
		object_drop(known);
		return fail(adErrNoCurrentRecord);
	}
	self->from = known;
	return S_OK;
}

static HRESULT WINAPI single_putref_Source(_ADORecord *face, IDispatch *source) { return take_recordset((single *)face, (IUnknown *)source); }

static HRESULT WINAPI single_get_Mode(_ADORecord *face, ConnectModeEnum *out) { return give_number(((single *)face)->mode, (LONG *)out); }

static HRESULT WINAPI single_put_Mode(_ADORecord *face, ConnectModeEnum mode)
{
	((single *)face)->mode = mode;
	return S_OK;
}

static HRESULT WINAPI single_get_ParentURL(_ADORecord *face, BSTR *out) { return !out ? E_POINTER : (*out = text_of(NULL)) ? S_OK : E_OUTOFMEMORY; }

static HRESULT WINAPI single_MoveRecord(_ADORecord *face, BSTR source, BSTR target, BSTR user, BSTR password, MoveRecordOptionsEnum options, VARIANT_BOOL later,
	BSTR *out)
{
	return fail(adErrFeatureNotAvailable);
}

static HRESULT WINAPI single_CopyRecord(_ADORecord *face, BSTR source, BSTR target, BSTR user, BSTR password, CopyRecordOptionsEnum options, VARIANT_BOOL later,
	BSTR *out)
{
	return fail(adErrFeatureNotAvailable);
}

static HRESULT WINAPI single_DeleteRecord(_ADORecord *face, BSTR source, VARIANT_BOOL later) { return fail(adErrFeatureNotAvailable); }

static HRESULT WINAPI single_Open(_ADORecord *face, VARIANT source, VARIANT on, ConnectModeEnum mode, RecordCreateOptionsEnum create, RecordOpenOptionsEnum options,
	BSTR user, BSTR password)
{
	const VARIANT *from = &source;
	while (V_VT(from) == (VT_BYREF | VT_VARIANT))
		from = V_VARIANTREF(from);
	if (V_VT(from) == VT_DISPATCH || V_VT(from) == VT_UNKNOWN)
		return take_recordset((single *)face, V_UNKNOWN(from));
	return fail(adErrFeatureNotAvailable);
}

static HRESULT WINAPI single_Close(_ADORecord *face)
{
	single *const self = (single *)face;
	if (!self->from)
		return fail(adErrObjectClosed);
	object_drop(self->from);
	self->from = NULL;
	return S_OK;
}

static HRESULT WINAPI single_get_Fields(_ADORecord *face, ADOFields **out)
{
	single *const self = (single *)face;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!self->from)
		return fail(adErrObjectClosed);
	object_add(&self->from->fields);
	*out = (ADOFields *)&self->from->fields;
	return S_OK;
}

static HRESULT WINAPI single_get_RecordType(_ADORecord *face, RecordTypeEnum *out) { return give_number(adSimpleRecord, (LONG *)out); }

static HRESULT WINAPI single_GetChildren(_ADORecord *face, _ADORecordset **out) { return fail(adErrFeatureNotAvailable); }

static HRESULT WINAPI single_Cancel(_ADORecord *face) { return S_OK; }

static _RecordVtbl single_methods = {OBJECT_METHODS, single_get_Properties, single_get_ActiveConnection, single_put_ActiveConnection,
	single_putref_ActiveConnection, single_get_State, single_get_Source, single_put_Source, single_putref_Source, single_get_Mode, single_put_Mode,
	single_get_ParentURL, single_MoveRecord, single_CopyRecord, single_DeleteRecord, single_Open, single_Close, single_get_Fields,
	single_get_RecordType, single_GetChildren, single_Cancel};

HRESULT record_create(IUnknown *outer, REFIID riid, void **out)
{
	single *const self = allocate(sizeof *self);
	HRESULT status;
	if (!self)
		return E_OUTOFMEMORY;
	object_start(&self->base, &single_methods, &single_kind, NULL);
	properties_start(&self->properties, &self->base);
	status = object_query(self, riid, out);
	object_drop(self);
	return status;
}
