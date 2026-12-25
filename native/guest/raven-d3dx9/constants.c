/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Constant tables: the names of a shader's registers, and values written into them by name. */
#include "effect.h"

scalar convert_scalar(scalar value, D3DXPARAMETER_TYPE from, D3DXPARAMETER_TYPE to)
{
	scalar out = value;
	if (from == to)
		return out;
	const float number = from == D3DXPT_FLOAT ? value.number : from == D3DXPT_BOOL ? value.truth ? 1.0f : 0.0f : (float)value.whole;
	switch (to) {
	case D3DXPT_FLOAT: out.number = number; break;
	case D3DXPT_INT: out.whole = from == D3DXPT_FLOAT ? (INT)number : from == D3DXPT_BOOL ? value.truth != 0 : value.whole; break;
	case D3DXPT_BOOL: out.truth = from == D3DXPT_FLOAT ? number != 0 : value.whole != 0; break;
	default: break;
	}
	return out;
}

BOOL take_value(const given_values *from, UINT flat, UINT element, UINT row, UINT column, UINT rows, D3DXPARAMETER_TYPE own, D3DXPARAMETER_TYPE as, scalar *out)
{
	scalar value;
	D3DXPARAMETER_TYPE type = D3DXPT_FLOAT;
	switch (from->kind) {
	case VALUES_VECTOR: {
		const UINT index = element * rows + row;
		if (index >= from->count || column > 3)
			return FALSE;
		value.number = ((const float *)((const D3DXVECTOR4 *)from->data + index))[column];
		break;
	}
	case VALUES_MATRIX:
	case VALUES_TRANSPOSED: {
		if (element >= from->count || row > 3 || column > 3)
			return FALSE;
		const D3DXMATRIX *const matrix = from->pointers ? from->pointers[element] : (const D3DXMATRIX *)from->data + element;
		value.number = from->kind == VALUES_MATRIX ? matrix->m[row][column] : matrix->m[column][row];
		break;
	}
	default:
		if (flat >= from->count)
			return FALSE;
		type = from->kind == VALUES_OWN ? own : from->kind == VALUES_BOOL ? D3DXPT_BOOL : from->kind == VALUES_INT ? D3DXPT_INT : D3DXPT_FLOAT;
		value.bits = ((const DWORD *)from->data)[flat];
		break;
	}
	*out = convert_scalar(value, type, as);
	return TRUE;
}

/* A constant, an element of an array or a member of a structure. Elements come before members, and those of an element are its own. */
typedef struct constant {
	D3DXCONSTANT_DESC desc;
	struct constant *elements, *members;
} constant;

typedef struct {
	ID3DXConstantTable ID3DXConstantTable_iface;
	LONG references;
	BYTE *data;
	UINT size;
	D3DXCONSTANTTABLE_DESC desc;
	constant *nodes;
	UINT node_count;
	BOOL pixel;
} table;

static void table_free(table *self)
{
	FREE(self->nodes);
	FREE(self->data);
	FREE(self);
}

/* The name of the interface changed with the last version of the library, the interface did not. */
static const GUID earlier_table = {0x9dca3190, 0x38b9, 0x4fc3, {0x92, 0xe3, 0x39, 0xc6, 0xdd, 0xfb, 0x35, 0x8b}};
static const GUID later_table = {0xab3c758f, 0x093e, 0x4356, {0xb7, 0x62, 0x4d, 0xb1, 0x8f, 0x1b, 0x3a, 0x01}};

static ULONG WINAPI table_add(ID3DXConstantTable *iface)
{
	return InterlockedIncrement(&((table *)iface)->references);
}

static HRESULT WINAPI table_query(ID3DXConstantTable *iface, REFIID riid, void **out)
{
	*out = IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ID3DXBuffer) || IsEqualIID(riid, &earlier_table) || IsEqualIID(riid, &later_table) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	table_add(iface);
	return S_OK;
}
