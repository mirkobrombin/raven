/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Variables that are numbers, the buffers they lie in and the texts of effects. */
#include "effect.h"

enum { REGISTER = 16, LANES = 4 };

UINT convert_number(UINT value, enum number from, enum number to)
{
	union { UINT bits; float value; } own = {value};
	if (from == to)
		return value;
	/* What is true counts as minus one, whatever the program put there. */
	if (from == NUMBER_BOOL) {
		own.value = -1;
		return !value ? 0 : to == NUMBER_FLOAT ? own.bits : ~0u;
	}
	if (to == NUMBER_BOOL)
		return (from == NUMBER_FLOAT ? own.value != 0 : value != 0) ? ~0u : 0;
	if (to == NUMBER_FLOAT) {
		own.value = from == NUMBER_UINT ? (float)value : (float)(int)value;
		return own.bits;
	}
	if (from != NUMBER_FLOAT)
		return value;
	/* Whole numbers of either sign, and none for what is too large or no number at all. */
	return own.value > -9.0e18f && own.value < 9.0e18f ? (UINT)(INT64)own.value : 0;
}

enum number number_of(D3D10_SHADER_VARIABLE_TYPE kind)
{
	return kind == D3D10_SVT_FLOAT ? NUMBER_FLOAT : kind == D3D10_SVT_INT ? NUMBER_INT : kind == D3D10_SVT_BOOL ? NUMBER_BOOL : NUMBER_UINT;
}

void variable_changed(variable *self)
{
	const variable *const buffer = self->kind == KIND_BUFFER ? self : self->buffer;
	if (buffer)
		buffer->at.buffer->changed = TRUE;
}

/* Annotations and what lies in no buffer keep the values they were given. */
static HRESULT may_change(const variable *self)
{
	return !self->effect ? E_FAIL : self->buffer || self->kind == KIND_BUFFER ? S_OK : D3DERR_INVALIDCALL;
}

/* A program may read and write on past the variable, over those that follow it in the buffer. */
static UINT room_after(const variable *self, UINT offset)
{
	const variable *const buffer = self->kind == KIND_BUFFER ? NULL : self->buffer;
	const UINT whole = buffer ? buffer->at.buffer->size - (UINT)(self->bytes - buffer->at.buffer->data) : self->type->unpacked;
	return offset < whole ? whole - offset : 0;
}

HRESULT WINAPI variable_set_raw(variable *self, void *data, UINT offset, UINT count)
{
	const HRESULT result = may_change(self);
	if (FAILED(result))
		return result;
	if (!self->bytes || !data)
		return D3DERR_INVALIDCALL;
	memcpy(self->bytes + offset, data, MIN(count, room_after(self, offset)));
	variable_changed(self);
	return S_OK;
}

HRESULT WINAPI variable_get_raw(variable *self, void *data, UINT offset, UINT count)
{
	if (!self->effect)
		return E_FAIL;
	if (!self->bytes || !data)
		return D3DERR_INVALIDCALL;
	memcpy(data, self->bytes + offset, MIN(count, room_after(self, offset)));
	return S_OK;
}

/* Values of scalars and vectors: the program's follow each other, the variable's start a register each. */
static HRESULT set_numbers(variable *self, const void *data, enum number kind, UINT first, UINT count)
{
	const HRESULT result = may_change(self);
	const UINT *from = data;
	if (FAILED(result))
		return result;
	if (!data)
		return E_INVALIDARG;
	const enum number own = number_of(self->type->kind);
	for (UINT index = first; count-- && index < things_of(self); ++index) {
		UINT *const to = (UINT *)(self->bytes + index * REGISTER);
		for (UINT lane = 0; lane < self->type->columns; ++lane)
			to[lane] = convert_number(*from++, kind, own);
	}
	variable_changed(self);
	return S_OK;
}

static HRESULT get_numbers(const variable *self, void *data, enum number kind, UINT first, UINT count)
{
	UINT *to = data;
	if (!self->effect)
		return E_FAIL;
	if (!data)
		return E_INVALIDARG;
	const enum number own = number_of(self->type->kind);
	for (UINT index = first; count-- && index < things_of(self); ++index) {
		const UINT *const from = (const UINT *)(self->bytes + index * REGISTER);
		for (UINT lane = 0; lane < self->type->columns; ++lane)
			*to++ = convert_number(from[lane], own, kind);
	}
	return S_OK;
}

/* A scalar's methods for one kind of number. An array is always set from its start, whatever place the program names. */
#define SCALAR_METHODS(name, c_type, number) \
	static HRESULT WINAPI scalar_set_##name(ID3D10EffectScalarVariable *iface, c_type value) \
	{ \
		return set_numbers((variable *)iface, &value, number, 0, 1); \
	} \
	static HRESULT WINAPI scalar_get_##name(ID3D10EffectScalarVariable *iface, c_type *value) \
	{ \
		return get_numbers((variable *)iface, value, number, 0, 1); \
	} \
	static HRESULT WINAPI scalar_set_all_##name(ID3D10EffectScalarVariable *iface, c_type *values, UINT first, UINT count) \
	{ \
		return set_numbers((variable *)iface, values, number, SCALAR_PLACE(first), count); \
	} \
	static HRESULT WINAPI scalar_get_all_##name(ID3D10EffectScalarVariable *iface, c_type *values, UINT first, UINT count) \
	{ \
		return get_numbers((variable *)iface, values, number, SCALAR_PLACE(first), count); \
	}
#define SCALAR_PLACE(first) ((void)(first), 0)
SCALAR_METHODS(float, float, NUMBER_FLOAT)
SCALAR_METHODS(int, int, NUMBER_INT)
SCALAR_METHODS(bool, BOOL, NUMBER_BOOL)

const ID3D10EffectScalarVariableVtbl scalar_methods = {VARIABLE_METHODS,
	.SetFloat = scalar_set_float, .GetFloat = scalar_get_float, .SetFloatArray = scalar_set_all_float, .GetFloatArray = scalar_get_all_float,
	.SetInt = scalar_set_int, .GetInt = scalar_get_int, .SetIntArray = scalar_set_all_int, .GetIntArray = scalar_get_all_int,
	.SetBool = scalar_set_bool, .GetBool = scalar_get_bool, .SetBoolArray = scalar_set_all_bool, .GetBoolArray = scalar_get_all_bool};

#define VECTOR_METHODS(name, c_type, number) \
	static HRESULT WINAPI vector_set_##name(ID3D10EffectVectorVariable *iface, c_type *value) \
	{ \
		return set_numbers((variable *)iface, value, number, 0, 1); \
	} \
	static HRESULT WINAPI vector_get_##name(ID3D10EffectVectorVariable *iface, c_type *value) \
	{ \
		return get_numbers((variable *)iface, value, number, 0, 1); \
	} \
	static HRESULT WINAPI vector_set_all_##name(ID3D10EffectVectorVariable *iface, c_type *values, UINT first, UINT count) \
	{ \
		return set_numbers((variable *)iface, values, number, first, count); \
	} \
	static HRESULT WINAPI vector_get_all_##name(ID3D10EffectVectorVariable *iface, c_type *values, UINT first, UINT count) \
	{ \
		return get_numbers((variable *)iface, values, number, first, count); \
	}
VECTOR_METHODS(float, float, NUMBER_FLOAT)
VECTOR_METHODS(int, int, NUMBER_INT)
VECTOR_METHODS(bool, BOOL, NUMBER_BOOL)

const ID3D10EffectVectorVariableVtbl vector_methods = {VARIABLE_METHODS,
	.SetBoolVector = vector_set_bool, .SetIntVector = vector_set_int, .SetFloatVector = vector_set_float,
	.GetBoolVector = vector_get_bool, .GetIntVector = vector_get_int, .GetFloatVector = vector_get_float,
	.SetBoolVectorArray = vector_set_all_bool, .SetIntVectorArray = vector_set_all_int, .SetFloatVectorArray = vector_set_all_float,
	.GetBoolVectorArray = vector_get_all_bool, .GetIntVectorArray = vector_get_all_int, .GetFloatVectorArray = vector_get_all_float};

/* ---- matrices ---- */

/* The bytes of one matrix, which end with the last value of its last register. What a program gives is kept as it is, also where a matrix is one
 * of whole numbers. */
static UINT matrix_bytes(const type *type)
{
	return type->elements ? type->element->unpacked : type->unpacked;
}

/* Matrices of the program have four rows of four, turned or not; a variable's registers hold its rows or its columns. A single
 * matrix whose registers are those of the variable is copied as it is, with what the program has beside a smaller one, and so is a turned one
 * that goes into columns; arrays take the values of each matrix alone. */
static HRESULT set_matrices(variable *self, const float *data, BOOL turned, BOOL single, UINT first, UINT count)
{
	const HRESULT result = may_change(self);
	if (FAILED(result))
		return result;
	if (!data)
		return E_INVALIDARG;
	const type *const type = self->type;
	const BOOL columns = type->form == D3D10_SVC_MATRIX_COLUMNS;
	const UINT values = matrix_bytes(type) / sizeof(float), lanes = columns ? type->rows : type->columns;
	const BOOL all = single && columns == turned;
	for (UINT index = first; count-- && index < things_of(self); ++index, data += LANES * LANES) {
		UINT *const to = (UINT *)(self->bytes + index * type->stride);
		for (UINT value = 0; value < values; ++value) {
			const UINT place = value / LANES, lane = value % LANES;
			if (all || lane < lanes)
				to[value] = ((const UINT *)data)[columns == turned ? value : lane * LANES + place];
		}
	}
	variable_changed(self);
	return S_OK;
}

static HRESULT get_matrices(const variable *self, float *data, BOOL turned, UINT first, UINT count)
{
	if (!self->effect)
		return E_FAIL;
	if (!data)
		return E_INVALIDARG;
	const type *const type = self->type;
	const BOOL columns = type->form == D3D10_SVC_MATRIX_COLUMNS;
	const UINT values = matrix_bytes(type) / sizeof(float), registers = columns ? type->columns : type->rows, lanes = columns ? type->rows : type->columns;
	for (UINT index = first; count-- && index < things_of(self); ++index, data += LANES * LANES) {
		const UINT *const from = (const UINT *)(self->bytes + index * type->stride);
		if (columns == turned) {
			for (UINT value = 0; value < values; ++value)
				((UINT *)data)[value] = from[value];
		} else {
			for (UINT place = 0; place < registers; ++place)
				for (UINT lane = 0; lane < lanes; ++lane)
					((UINT *)data)[lane * LANES + place] = from[place * LANES + lane];
		}
	}
	return S_OK;
}

#define MATRIX_METHODS(name, turned) \
	static HRESULT WINAPI matrix_set##name(ID3D10EffectMatrixVariable *iface, float *data) \
	{ \
		return set_matrices((variable *)iface, data, turned, TRUE, 0, 1); \
	} \
	static HRESULT WINAPI matrix_get##name(ID3D10EffectMatrixVariable *iface, float *data) \
	{ \
		return get_matrices((variable *)iface, data, turned, 0, 1); \
	} \
	static HRESULT WINAPI matrix_set_all##name(ID3D10EffectMatrixVariable *iface, float *data, UINT first, UINT count) \
	{ \
		return set_matrices((variable *)iface, data, turned, FALSE, first, count); \
	} \
	static HRESULT WINAPI matrix_get_all##name(ID3D10EffectMatrixVariable *iface, float *data, UINT first, UINT count) \
	{ \
		return get_matrices((variable *)iface, data, turned, first, count); \
	}
MATRIX_METHODS(_plain, FALSE)
MATRIX_METHODS(_turned, TRUE)

const ID3D10EffectMatrixVariableVtbl matrix_methods = {VARIABLE_METHODS,
	.SetMatrix = matrix_set_plain, .GetMatrix = matrix_get_plain, .SetMatrixArray = matrix_set_all_plain, .GetMatrixArray = matrix_get_all_plain,
	.SetMatrixTranspose = matrix_set_turned, .GetMatrixTranspose = matrix_get_turned, .SetMatrixTransposeArray = matrix_set_all_turned,
	.GetMatrixTransposeArray = matrix_get_all_turned};

/* ---- texts ---- */

static HRESULT WINAPI string_get_all(ID3D10EffectStringVariable *iface, const char **out, UINT first, UINT count)
{
	const variable *const self = (variable *)iface;
	if (!self->effect)
		return E_FAIL;
	if (!out)
		return E_INVALIDARG;
	for (UINT index = first; count-- && index < things_of(self); ++index)
		*out++ = self->at.texts[index];
	return S_OK;
}

static HRESULT WINAPI string_get(ID3D10EffectStringVariable *iface, const char **out)
{
	return string_get_all(iface, out, 0, 1);
}

const ID3D10EffectStringVariableVtbl string_methods = {VARIABLE_METHODS, .GetString = string_get, .GetStringArray = string_get_all};

/* ---- buffers ---- */

/* Brings what the program changed to the device, unless it has put a buffer of its own in place. */
HRESULT buffer_flush(variable *self)
{
	buffer_data *const data = self->at.buffer;
	ID3D10Device *const device = self->effect->device;
	if (data->changed && !data->given && !data->given_view && data->own) {
		CALL(device, UpdateSubresource, (ID3D10Resource *)data->own, 0, NULL, data->data, data->size, data->size);
		data->changed = FALSE;
	}
	return S_OK;
}

/* A null one brings the effect's own back. */
static void replace(IUnknown **place, IUnknown *with)
{
	if (with)
		CALL(with, AddRef);
	if (*place)
		CALL(*place, Release);
	*place = with;
}

static HRESULT WINAPI buffer_set(ID3D10EffectConstantBuffer *iface, ID3D10Buffer *buffer)
{
	variable *const self = (variable *)iface;
	if (!self->effect)
		return E_FAIL;
	if (self->type->kind != D3D10_SVT_CBUFFER)
		return D3DERR_INVALIDCALL;
	replace((IUnknown **)&self->at.buffer->given, (IUnknown *)buffer);
	return S_OK;
}

static HRESULT WINAPI buffer_get(ID3D10EffectConstantBuffer *iface, ID3D10Buffer **out)
{
	const variable *const self = (variable *)iface;
	if (!self->effect)
		return E_FAIL;
	if (self->type->kind != D3D10_SVT_CBUFFER || !out)
		return D3DERR_INVALIDCALL;
	*out = self->at.buffer->given ? self->at.buffer->given : self->at.buffer->own;
	if (*out)
		CALL(*out, AddRef);
	return S_OK;
}

static HRESULT WINAPI buffer_set_view(ID3D10EffectConstantBuffer *iface, ID3D10ShaderResourceView *view)
{
	variable *const self = (variable *)iface;
	if (!self->effect)
		return E_FAIL;
	if (self->type->kind != D3D10_SVT_TBUFFER)
		return D3DERR_INVALIDCALL;
	replace((IUnknown **)&self->at.buffer->given_view, (IUnknown *)view);
	return S_OK;
}

static HRESULT WINAPI buffer_get_view(ID3D10EffectConstantBuffer *iface, ID3D10ShaderResourceView **out)
{
	const variable *const self = (variable *)iface;
	if (!self->effect)
		return E_FAIL;
	if (self->type->kind != D3D10_SVT_TBUFFER || !out)
		return D3DERR_INVALIDCALL;
	*out = self->at.buffer->given_view ? self->at.buffer->given_view : self->at.buffer->own_view;
	if (*out)
		CALL(*out, AddRef);
	return S_OK;
}

const ID3D10EffectConstantBufferVtbl buffer_methods = {VARIABLE_METHODS,
	.SetConstantBuffer = buffer_set, .GetConstantBuffer = buffer_get, .SetTextureBuffer = buffer_set_view, .GetTextureBuffer = buffer_get_view};
