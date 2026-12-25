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

static ULONG WINAPI table_release(ID3DXConstantTable *iface)
{
	const ULONG left = InterlockedDecrement(&((table *)iface)->references);
	if (!left)
		table_free((table *)iface);
	return left;
}

static void *WINAPI table_pointer(ID3DXConstantTable *iface)
{
	return ((table *)iface)->data;
}

static DWORD WINAPI table_size(ID3DXConstantTable *iface)
{
	return ((table *)iface)->size;
}

static HRESULT WINAPI table_desc(ID3DXConstantTable *iface, D3DXCONSTANTTABLE_DESC *out)
{
	if (!out)
		return D3DERR_INVALIDCALL;
	*out = ((table *)iface)->desc;
	return D3D_OK;
}

/* A handle is one of the table's own constants, or the name of one: "lights[2].color". */

static constant *find_name(const table *self, constant *parent, const char *name)
{
	constant *found = NULL, *const list = parent ? parent->members : self->nodes;
	const UINT count = parent ? parent->members ? parent->desc.StructMembers : 0 : self->desc.Constants;
	const size_t length = strcspn(name, ".[");
	for (UINT index = 0; index < count && !found; ++index)
		if (list[index].desc.Name && !strncmp(list[index].desc.Name, name, length) && !list[index].desc.Name[length])
			found = &list[index];
	name += length;
	while (found && *name == '[') {
		UINT index = 0;
		for (++name; *name >= '0' && *name <= '9'; ++name)
			index = index * 10 + (*name - '0');
		if (*name++ != ']' || index >= found->desc.Elements)
			return NULL;
		found = found->elements ? &found->elements[index] : found;
	}
	if (!found || !*name)
		return found;
	return *name == '.' ? find_name(self, found, name + 1) : NULL;
}

static constant *known(const table *self, D3DXHANDLE handle)
{
	if (!handle)
		return NULL;
	if ((const char *)handle >= (const char *)self->nodes && (const char *)handle < (const char *)(self->nodes + self->node_count))
		return (constant *)(void *)(uintptr_t)handle;
	return find_name(self, NULL, handle);
}

static HRESULT WINAPI table_constant_desc(ID3DXConstantTable *iface, D3DXHANDLE handle, D3DXCONSTANT_DESC *out, UINT *count)
{
	const constant *const own = known((table *)iface, handle);
	if (!own)
		return D3DERR_INVALIDCALL;
	if (out)
		*out = own->desc;
	if (count)
		*count = 1;
	return D3D_OK;
}

static UINT WINAPI table_sampler(ID3DXConstantTable *iface, D3DXHANDLE handle)
{
	const constant *const own = known((table *)iface, handle);
	return own && own->desc.RegisterSet == D3DXRS_SAMPLER ? own->desc.RegisterIndex : (UINT)-1;
}

static D3DXHANDLE WINAPI table_constant(ID3DXConstantTable *iface, D3DXHANDLE handle, UINT index)
{
	const table *const self = (table *)iface;
	const constant *const parent = known(self, handle);
	if (handle)
		return parent && parent->members && index < parent->desc.StructMembers ? (D3DXHANDLE)&parent->members[index] : NULL;
	return index < self->desc.Constants ? (D3DXHANDLE)&self->nodes[index] : NULL;
}

static D3DXHANDLE WINAPI table_constant_by_name(ID3DXConstantTable *iface, D3DXHANDLE handle, const char *name)
{
	const table *const self = (table *)iface;
	constant *const parent = known(self, handle);
	return name && (!handle || parent) ? (D3DXHANDLE)find_name(self, parent, name) : NULL;
}
