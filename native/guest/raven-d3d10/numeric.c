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
