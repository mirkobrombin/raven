/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: the Command and its Parameters. */
#include "ado.h"

typedef struct {
	object base;
	WCHAR *name;
	DataTypeEnum type;
	ParameterDirectionEnum direction;
	ADO_LONGPTR size;
	LONG attributes;
	BYTE precision, scale;
	BOOL adding;
	VARIANT value;
	collection properties;
} parameter;

typedef struct {
	object base;
	ADOCommandConstruction construction;
	collection parameters, properties;
	connection *active;
	WCHAR *text, *name, *dialect;
	LONG timeout;
	CommandTypeEnum type;
	BOOL prepared, by_name;
	/* The command of the provider a prepared one keeps, and with how many arguments it was prepared. */
	ICommandText *ready;
	int ready_count;
	/* The provider was asked for the parameters of the procedure. */
	BOOL asked;
} command;

static HRESULT set_text(WCHAR **into, const WCHAR *text)
{
	WCHAR *const made = copy_text(text ? text : L"");
	if (!made)
		return E_OUTOFMEMORY;
	release_memory(*into);
	*into = made;
	return S_OK;
}

static HRESULT give_text(const WCHAR *text, BSTR *out) { return !out ? E_POINTER : (*out = text_of(text)) ? S_OK : E_OUTOFMEMORY; }

static HRESULT give_number(LONG number, LONG *out)
{
	if (!out)
		return E_POINTER;
	*out = number;
	return S_OK;
}

static HRESULT give_object(void *from, void **out)
{
	if (!out)
		return E_POINTER;
	if ((*out = from))
		object_add(from);
	return S_OK;
}

/* the parameter */

static void parameter_end(object *base)
{
	parameter *const self = (parameter *)base;
	collection_clear(&self->properties);
	VariantClear(&self->value);
	release_memory(self->name);
	release_memory(self);
}

static const WCHAR *parameter_called(const object *base) { return ((const parameter *)base)->name; }

static const kind parameter_kind = {"Parameter", {&IID__Parameter, &IID__ADO}, parameter_end, NULL, -1, parameter_called};

static HRESULT WINAPI parameter_get_Properties(_ADOParameter *face, ADOProperties **out)
{
	return give_object(&((parameter *)face)->properties, (void **)out);
}

static HRESULT WINAPI parameter_get_Name(_ADOParameter *face, BSTR *out) { return give_text(((parameter *)face)->name, out); }

static HRESULT WINAPI parameter_put_Name(_ADOParameter *face, BSTR name) { return set_text(&((parameter *)face)->name, name); }

static HRESULT WINAPI parameter_get_Value(_ADOParameter *face, VARIANT *out)
{
	if (!out)
		return E_POINTER;
	VariantInit(out);
	return VariantCopy(out, &((parameter *)face)->value);
}

static HRESULT WINAPI parameter_put_Value(_ADOParameter *face, VARIANT value)
{
	parameter *const self = (parameter *)face;
	column as = {0};
	VARIANT fitted;
	HRESULT status;
	as.type = self->type;
	self->adding = FALSE;
	if (self->type == adEmpty || V_VT(&value) == VT_EMPTY) {
		VariantInit(&fitted);
		status = VariantCopyInd(&fitted, &value);
	} else {
		status = fit_value(&as, &value, &fitted);
	}
	if (FAILED(status))
		return status;
	VariantClear(&self->value);
	self->value = fitted;
	return S_OK;
}

static HRESULT WINAPI parameter_get_Type(_ADOParameter *face, DataTypeEnum *out) { return give_number(((parameter *)face)->type, (LONG *)out); }

static HRESULT WINAPI parameter_put_Type(_ADOParameter *face, DataTypeEnum type)
{
	((parameter *)face)->type = type;
	return S_OK;
}

static HRESULT WINAPI parameter_put_Direction(_ADOParameter *face, ParameterDirectionEnum direction)
{
	if (direction < adParamUnknown || direction > adParamReturnValue)
		return fail(adErrInvalidArgument);
	((parameter *)face)->direction = direction;
	return S_OK;
}

static HRESULT WINAPI parameter_get_Direction(_ADOParameter *face, ParameterDirectionEnum *out)
{
	return give_number(((parameter *)face)->direction, (LONG *)out);
}

static HRESULT WINAPI parameter_put_Precision(_ADOParameter *face, BYTE precision)
{
	((parameter *)face)->precision = precision;
	return S_OK;
}

static HRESULT WINAPI parameter_get_Precision(_ADOParameter *face, BYTE *out)
{
	if (!out)
		return E_POINTER;
	*out = ((parameter *)face)->precision;
	return S_OK;
}

static HRESULT WINAPI parameter_put_NumericScale(_ADOParameter *face, BYTE scale)
{
	((parameter *)face)->scale = scale;
	return S_OK;
}

static HRESULT WINAPI parameter_get_NumericScale(_ADOParameter *face, BYTE *out)
{
	if (!out)
		return E_POINTER;
	*out = ((parameter *)face)->scale;
	return S_OK;
}

static HRESULT WINAPI parameter_put_Size(_ADOParameter *face, ADO_LONGPTR size)
{
	((parameter *)face)->size = size;
	return S_OK;
}

static HRESULT WINAPI parameter_get_Size(_ADOParameter *face, ADO_LONGPTR *out)
{
	if (!out)
		return E_POINTER;
	*out = ((parameter *)face)->size;
	return S_OK;
}
