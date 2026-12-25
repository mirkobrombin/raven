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
