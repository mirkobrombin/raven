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

HRESULT field_set(recordset *of, int column, const VARIANT *value)
{
	VARIANT fitted;
	record *row;
	HRESULT status;
	if (FAILED(status = row_of(of, &row)) || FAILED(status = fit_value(of->data->columns + column, value, &fitted)))
		return status;
	return place_value(of, column, &fitted);
}

HRESULT field_column(recordset *of, const VARIANT *index, int *column)
{
	if ((*column = collection_find(&of->fields, index)) >= 0)
		return S_OK;
	return fail(of->data ? adErrItemNotFound : adErrObjectClosed);
}

static BOOL is_binary(DataTypeEnum type) { return type == adBinary || type == adVarBinary || type == adLongVarBinary; }

static HRESULT WINAPI field_get_Properties(ADOField *face, ADOProperties **out)
{
	field *const self = (field *)face;
	const column *of;
	if (!out)
		return E_POINTER;
	if (!self->properties.count && self->of && self->of->data) {
		table_describe(self->of->data);
		if ((of = column_of(self))) {
			const struct {
				const WCHAR *name, *text;
			} texts[] = {{L"BASECATALOGNAME", of->base_catalog}, {L"BASESCHEMANAME", of->base_schema}, {L"BASETABLENAME", of->base_table},
				{L"BASECOLUMNNAME", of->base_name}};
			const struct {
				const WCHAR *name;
				BOOL is;
			} marks[] = {{L"KEYCOLUMN", of->key}, {L"ISAUTOINCREMENT", of->automatic}, {L"OPTIMIZE", FALSE}};
			VARIANT value;
			int index;
			for (index = 0; index < (int)ARRAYSIZE(texts); ++index) {
				V_VT(&value) = texts[index].text ? VT_BSTR : VT_NULL;
				if (texts[index].text)
					V_BSTR(&value) = SysAllocString(texts[index].text);
				properties_add(&self->properties, texts[index].name, DBTYPE_BSTR, adPropRead | adPropOptional, &value, NULL);
				VariantClear(&value);
			}
			for (index = 0; index < (int)ARRAYSIZE(marks); ++index) {
				V_VT(&value) = VT_BOOL;
				V_BOOL(&value) = marks[index].is ? VARIANT_TRUE : VARIANT_FALSE;
				properties_add(&self->properties, marks[index].name, DBTYPE_BOOL, adPropRead | adPropOptional | (index == 2 ? adPropWrite : 0), &value, NULL);
			}
		}
	}
	object_add(&self->properties);
	*out = (ADOProperties *)&self->properties;
	return S_OK;
}

static HRESULT WINAPI field_get_ActualSize(ADOField *face, ADO_LONGPTR *out)
{
	const field *const self = (field *)face;
	const column *const of = column_of(self);
	const VARIANT *value;
	HRESULT status;
	record *row;
	if (!out)
		return E_POINTER;
	*out = 0;
	if (FAILED(status = row_of(self->of, &row)))
		return status;
	value = row->now + self->column;
	switch (V_VT(value)) {
	case VT_EMPTY: case VT_NULL:
		break;
	case VT_BSTR:
		*out = SysStringLen(V_BSTR(value));
		if (of->type == adWChar || of->type == adVarWChar || of->type == adLongVarWChar || of->type == adBSTR)
			*out *= sizeof(WCHAR);
		break;
	case VT_ARRAY | VT_UI1:
		*out = V_ARRAY(value)->rgsabound[0].cElements;
		break;
	default:
		*out = of->size;
	}
	return S_OK;
}

static HRESULT WINAPI field_get_Attributes(ADOField *face, long *out)
{
	const column *const of = column_of((field *)face);
	if (!out)
		return E_POINTER;
	if (!of)
		return fail(adErrObjectNotSet);
	*out = of->attributes | (of->key ? adFldKeyColumn : 0);
	return S_OK;
}

static HRESULT WINAPI field_get_DefinedSize(ADOField *face, ADO_LONGPTR *out)
{
	const column *const of = column_of((field *)face);
	if (!out)
		return E_POINTER;
	if (!of)
		return fail(adErrObjectNotSet);
	*out = of->size;
	return S_OK;
}

static HRESULT WINAPI field_get_Name(ADOField *face, BSTR *out)
{
	const column *const of = column_of((field *)face);
	if (!out)
		return E_POINTER;
	return !of ? fail(adErrObjectNotSet) : (*out = text_of(of->name)) ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI field_get_Type(ADOField *face, DataTypeEnum *out)
{
	const column *const of = column_of((field *)face);
	if (!out)
		return E_POINTER;
	if (!of)
		return fail(adErrObjectNotSet);
	*out = of->type;
	return S_OK;
}

static HRESULT WINAPI field_get_Value(ADOField *face, VARIANT *out)
{
	const field *const self = (field *)face;
	return out ? field_get(self->of, self->column, out) : E_POINTER;
}

static HRESULT WINAPI field_put_Value(ADOField *face, VARIANT value)
{
	field *const self = (field *)face;
	self->chunked = NULL;
	return field_set(self->of, self->column, &value);
}

static HRESULT WINAPI field_get_Precision(ADOField *face, BYTE *out)
{
	const column *const of = column_of((field *)face);
	if (!out)
		return E_POINTER;
	if (!of)
		return fail(adErrObjectNotSet);
	*out = of->precision;
	return S_OK;
}

static HRESULT WINAPI field_get_NumericScale(ADOField *face, BYTE *out)
{
	const column *const of = column_of((field *)face);
	if (!out)
		return E_POINTER;
	if (!of)
		return fail(adErrObjectNotSet);
	*out = of->scale;
	return S_OK;
}

static HRESULT WINAPI field_AppendChunk(ADOField *face, VARIANT piece)
{
	field *const self = (field *)face;
	const column *const of = column_of(self);
	record *row;
	VARIANT joined;
	HRESULT status = row_of(self->of, &row);
	if (FAILED(status))
		return status;
	VariantInit(&joined);
	if (self->chunked == row && self->adding)
		VariantCopy(&joined, row->now + self->column);
	if (FAILED(status = append_piece(&joined, &piece, is_binary(of->type)))) {
		VariantClear(&joined);
		return status;
	}
	self->chunked = row;
	self->adding = TRUE;
	return place_value(self->of, self->column, &joined);
}

static HRESULT WINAPI field_GetChunk(ADOField *face, long length, VARIANT *out)
{
	field *const self = (field *)face;
	const VARIANT *value;
	HRESULT status;
	record *row;
	LONG whole;
	if (!out)
		return E_POINTER;
	VariantInit(out);
	if (FAILED(status = row_of(self->of, &row)))
		return status;
	value = row->now + self->column;
	if (V_VT(value) != VT_BSTR && V_VT(value) != (VT_ARRAY | VT_UI1) && V_VT(value) != VT_NULL)
		return fail(adErrIllegalOperation);
	if (self->chunked != row || self->adding)
		self->given = 0;
	self->chunked = row;
	self->adding = FALSE;
	V_VT(out) = VT_NULL;
	whole = V_VT(value) == VT_NULL ? 0 : V_VT(value) == VT_BSTR ? (LONG)SysStringLen(V_BSTR(value)) : (LONG)V_ARRAY(value)->rgsabound[0].cElements;
	/* After the last piece comes nothing, and then the first again. */
	if (self->given >= whole || length <= 0) {
		self->given = 0;
		return S_OK;
	}
	length = min(length, whole - self->given);
	if (V_VT(value) == VT_BSTR) {
		if (!(V_BSTR(out) = SysAllocStringLen(V_BSTR(value) + self->given, length)))
			return E_OUTOFMEMORY;
		V_VT(out) = VT_BSTR;
	} else {
		if (!(V_ARRAY(out) = SafeArrayCreateVector(VT_UI1, 0, length)))
			return E_OUTOFMEMORY;
		CopyMemory(V_ARRAY(out)->pvData, (const BYTE *)V_ARRAY(value)->pvData + self->given, length);
		V_VT(out) = VT_ARRAY | VT_UI1;
	}
	self->given += length;
	return S_OK;
}

static HRESULT WINAPI field_get_OriginalValue(ADOField *face, VARIANT *out)
{
	const field *const self = (field *)face;
	const VARIANT *from;
	HRESULT status;
	record *row;
	if (!out)
		return E_POINTER;
	VariantInit(out);
	if (FAILED(status = row_of(self->of, &row)))
		return status;
	from = row->before ? row->before : self->of->edited == row ? self->of->kept : row->now;
	return VariantCopy(out, (VARIANT *)from + self->column);
}

static HRESULT WINAPI field_get_DataFormat(ADOField *face, IUnknown **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return S_OK;
}

static HRESULT WINAPI field_putref_DataFormat(ADOField *face, IUnknown *format) { return format ? fail(adErrFeatureNotAvailable) : S_OK; }

/* What a column is may be changed as long as the program itself makes the recordset and has not opened it. */
static column *changeable(ADOField *face, HRESULT *status)
{
	field *const self = (field *)face;
	column *const of = (column *)column_of(self);
	*status = of && self->of->fabricated && !self->of->open ? S_OK : fail(adErrIllegalOperation);
	return of;
}

#define FIELD_PUT(name, type, what) \
	static HRESULT WINAPI field_put_##name(ADOField *face, type value) \
	{ \
		HRESULT status; \
		column *const of = changeable(face, &status); \
		if (SUCCEEDED(status)) \
			of->what = value; \
		return status; \
	}
FIELD_PUT(Precision, BYTE, precision)
FIELD_PUT(NumericScale, BYTE, scale)
FIELD_PUT(Type, DataTypeEnum, type)
FIELD_PUT(DefinedSize, ADO_LONGPTR, size)
FIELD_PUT(Attributes, long, attributes)

static HRESULT WINAPI field_get_Status(ADOField *face, long *out)
{
	if (!out)
		return E_POINTER;
	*out = adFieldOK;
	return S_OK;
}

static FieldVtbl field_methods = {OBJECT_METHODS, field_get_Properties, field_get_ActualSize, field_get_Attributes, field_get_DefinedSize,
	field_get_Name, field_get_Type, field_get_Value, field_put_Value, field_get_Precision, field_get_NumericScale, field_AppendChunk, field_GetChunk,
	field_get_OriginalValue, field_get_OriginalValue, field_get_DataFormat, field_putref_DataFormat, field_put_Precision, field_put_NumericScale,
	field_put_Type, field_put_DefinedSize, field_put_Attributes, field_get_Status};

static HRESULT add_field(recordset *of, int column)
{
	field *const made = allocate(sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	object_start(&made->base, &field_methods, &field_kind, &of->base);
	properties_start(&made->properties, &made->base);
	made->of = of;
	made->column = column;
	return collection_add(&of->fields, &made->base);
}

HRESULT fields_fill(recordset *of)
{
	HRESULT status = S_OK;
	int index;
	for (index = 0; index < of->data->column_count && SUCCEEDED(status); ++index)
		status = add_field(of, index);
	return status;
}

void fields_empty(recordset *of)
{
	int index;
	for (index = 0; index < of->fields.count; ++index)
		((field *)of->fields.items[index])->of = NULL;
	collection_clear(&of->fields);
}

/* the collection */

static const kind fields_kind = {"Fields", {&IID_Fields, &IID_Fields20, &IID_Fields15, &IID__ADOCollection}, NULL, NULL, 1};

static HRESULT WINAPI fields_get_Item(ADOFields *face, VARIANT index, ADOField **out) { return collection_item((collection *)face, &index, (void **)out); }

/* How many bytes a value of a type takes that has no length of its own. */
static ADO_LONGPTR size_of_type(DataTypeEnum type)
{
	switch ((int)type) {
	case adTinyInt: case adUnsignedTinyInt:
		return 1;
	case adSmallInt: case adUnsignedSmallInt: case adBoolean:
		return 2;
	case adInteger: case adUnsignedInt: case adSingle: case adError:
		return 4;
	case adBigInt: case adUnsignedBigInt: case adDouble: case adCurrency: case adDate: case adFileTime:
		return 8;
	case adDBDate: case adDBTime:
		return 6;
	case adDBTimeStamp: case adGUID: case adDecimal: case adVariant:
		return 16;
	case adNumeric:
		return 19;
	}
	return 0;
}

static HRESULT WINAPI fields_Append(ADOFields *face, BSTR name, DataTypeEnum type, ADO_LONGPTR size, FieldAttributeEnum attributes, VARIANT value)
{
	recordset *const of = CONTAINING_RECORD(face, recordset, fields);
	VARIANT wanted;
	HRESULT status;
	if (of->open)
		return fail(adErrObjectOpen);
	if (of->source || of->command)
		return fail(adErrIllegalOperation);
	V_VT(&wanted) = VT_BSTR;
	V_BSTR(&wanted) = name;
	if (!name || collection_find(&of->fields, &wanted) >= 0)
		return fail(name ? adErrObjectInCollection : adErrInvalidArgument);
	if (!of->data && !(of->data = table_new()))
		return E_OUTOFMEMORY;
	of->fabricated = TRUE;
	status = table_column(of->data, name, type, size > 0 ? size : size_of_type(type), attributes == adFldUnspecified ? adFldUnknownUpdatable : attributes);
	return FAILED(status) ? status : add_field(of, of->data->column_count - 1);
}

static HRESULT WINAPI fields_OldAppend(ADOFields *face, BSTR name, DataTypeEnum type, ADO_LONGPTR size, FieldAttributeEnum attributes)
{
	VARIANT nothing;
	VariantInit(&nothing);
	return fields_Append(face, name, type, size, attributes, nothing);
}

static HRESULT WINAPI fields_Delete(ADOFields *face, VARIANT index)
{
	recordset *const of = CONTAINING_RECORD(face, recordset, fields);
	HRESULT status;
	int place, each;
	if (of->open || !of->fabricated)
		return fail(adErrIllegalOperation);
	if (FAILED(status = field_column(of, &index, &place)))
		return status;
	((field *)of->fields.items[place])->of = NULL;
	collection_remove(&of->fields, place);
	release_memory(of->data->columns[place].name);
	--of->data->column_count;
	MoveMemory(of->data->columns + place, of->data->columns + place + 1, (of->data->column_count - place) * sizeof *of->data->columns);
	for (each = place; each < of->fields.count; ++each)
		--((field *)of->fields.items[each])->column;
	return S_OK;
}

/* These belong to the fields of a Record. */
static HRESULT WINAPI fields_Update(ADOFields *face) { return fail(adErrIllegalOperation); }

static HRESULT WINAPI fields_Resync(ADOFields *face, ResyncEnum values) { return fail(adErrIllegalOperation); }

static HRESULT WINAPI fields_CancelUpdate(ADOFields *face) { return fail(adErrIllegalOperation); }

static FieldsVtbl fields_methods = {COLLECTION_METHODS, fields_get_Item, fields_OldAppend, fields_Delete, fields_Append, fields_Update,
	fields_Resync, fields_CancelUpdate};

void fields_start(collection *self, object *owner) { object_start(&self->base, &fields_methods, &fields_kind, owner); }
