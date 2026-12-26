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

static D3DXHANDLE WINAPI table_element(ID3DXConstantTable *iface, D3DXHANDLE handle, UINT index)
{
	const constant *const own = known((table *)iface, handle);
	if (!own || index >= own->desc.Elements)
		return NULL;
	return (D3DXHANDLE)(own->elements ? &own->elements[index] : own);
}

void send_registers(register_run *run)
{
	const state_target *const to = &run->target;
	const float *const numbers = (const float *)run->data;
	const INT *const integers = (const INT *)run->data;
	const BOOL *const truths = (const BOOL *)run->data;
	HRESULT result = D3D_OK;
	if (!run->count)
		return;
#define SEND(call, values) \
	(to->manager ? run->pixel ? to->manager->lpVtbl->SetPixelShader##call(to->manager, run->first, values, run->count) \
			: to->manager->lpVtbl->SetVertexShader##call(to->manager, run->first, values, run->count) \
		: run->pixel ? IDirect3DDevice9_SetPixelShader##call(to->device, run->first, values, run->count) \
			: IDirect3DDevice9_SetVertexShader##call(to->device, run->first, values, run->count))
	if (run->set == D3DXRS_FLOAT4)
		result = SEND(ConstantF, numbers);
	else if (run->set == D3DXRS_INT4)
		result = SEND(ConstantI, integers);
	else if (run->set == D3DXRS_BOOL)
		result = SEND(ConstantB, truths);
#undef SEND
	if (FAILED(result))
		run->result = result;
	run->count = 0;
}

void put_register(register_run *run, D3DXREGISTER_SET set, UINT index, const DWORD *values)
{
	if (run->count && (set != run->set || index != run->first + run->count || run->count == COUNT(run->data)))
		send_registers(run);
	if (!run->count) {
		run->set = set;
		run->first = index;
	}
	if (set == D3DXRS_BOOL)
		((DWORD *)run->data)[run->count++] = *values;
	else
		memcpy(run->data[run->count++], values, sizeof *run->data);
}

/* One scalar, vector or matrix: the registers hold the rows of a matrix or its columns, by the way it was declared. */
static void set_leaf(register_run *run, const constant *own, const given_values *from, UINT *flat, UINT element)
{
	const D3DXCONSTANT_DESC *const desc = &own->desc;
	const BOOL by_columns = desc->Class == D3DXPC_MATRIX_COLUMNS;
	const D3DXPARAMETER_TYPE as = desc->RegisterSet == D3DXRS_BOOL ? D3DXPT_BOOL : desc->RegisterSet == D3DXRS_INT4 ? D3DXPT_INT : D3DXPT_FLOAT;
	const UINT rows = MIN(desc->Rows, 4), columns = MIN(desc->Columns, 4), base = *flat;
	DWORD values[4][4] = {{0}};
	UINT given = 0;
	*flat += rows * columns;
	for (UINT row = 0; row < rows; ++row)
		for (UINT column = 0; column < columns; ++column) {
			scalar value;
			if (!take_value(from, base + row * columns + column, element, row, column, rows, desc->Type, as, &value))
				continue;
			++given;
			if (as == D3DXPT_BOOL)
				((DWORD *)values)[row * columns + column] = value.bits;
			else if (by_columns)
				values[column][row] = value.bits;
			else
				values[row][column] = value.bits;
		}
	if (!given)
		return;
	const UINT needed = as == D3DXPT_BOOL ? rows * columns : by_columns ? columns : rows;
	for (UINT index = 0; index < MIN(needed, desc->RegisterCount); ++index)
		put_register(run, desc->RegisterSet, desc->RegisterIndex + index, as == D3DXPT_BOOL ? (DWORD *)values + index : values[index]);
}

static void set_node(register_run *run, const constant *own, const given_values *from, UINT *flat, UINT element)
{
	if (own->elements) {
		for (UINT index = 0; index < own->desc.Elements; ++index)
			set_node(run, &own->elements[index], from, flat, index);
	} else if (own->desc.Class == D3DXPC_STRUCT) {
		for (UINT index = 0; index < own->desc.StructMembers; ++index)
			set_node(run, &own->members[index], from, flat, 0);
	} else if (own->desc.Class != D3DXPC_OBJECT) {
		set_leaf(run, own, from, flat, element);
	}
}

static HRESULT set_values(ID3DXConstantTable *iface, IDirect3DDevice9 *device, D3DXHANDLE handle, enum values_kind kind, const void *data,
	const D3DXMATRIX *const *pointers, UINT count)
{
	const table *const self = (table *)iface;
	const constant *const own = known(self, handle);
	UINT flat = 0;
	if (!own || !device || (!data && !pointers))
		return D3DERR_INVALIDCALL;
	register_run *const run = ALLOC(sizeof *run);
	if (!run)
		return E_OUTOFMEMORY;
	const given_values from = {kind, data, pointers, count};
	run->target.device = device;
	run->pixel = self->pixel;
	set_node(run, own, &from, &flat, 0);
	send_registers(run);
	const HRESULT result = run->result;
	FREE(run);
	return result;
}

static void map_node(const constant *own, UINT first, UINT *map, UINT *flat)
{
	const D3DXCONSTANT_DESC *const desc = &own->desc;
	if (own->elements) {
		for (UINT index = 0; index < desc->Elements; ++index)
			map_node(&own->elements[index], first, map, flat);
	} else if (desc->Class == D3DXPC_STRUCT) {
		for (UINT index = 0; index < desc->StructMembers; ++index)
			map_node(&own->members[index], first, map, flat);
	} else if (desc->Class != D3DXPC_OBJECT) {
		const BOOL by_columns = desc->Class == D3DXPC_MATRIX_COLUMNS, truths = desc->RegisterSet == D3DXRS_BOOL;
		for (UINT row = 0; row < desc->Rows; ++row)
			for (UINT column = 0; column < desc->Columns; ++column) {
				const UINT line = truths ? row * desc->Columns + column : by_columns ? column : row, part = by_columns ? row : column;
				if (line < desc->RegisterCount && part < 4)
					map[truths ? desc->RegisterIndex - first + line : (desc->RegisterIndex - first + line) * 4 + part] = 1 + *flat + row * desc->Columns + column;
			}
		*flat += desc->Rows * desc->Columns;
	}
}

void map_constant(ID3DXConstantTable *iface, D3DXHANDLE handle, UINT *map)
{
	const constant *const own = known((table *)iface, handle);
	UINT flat = 0;
	if (own)
		map_node(own, own->desc.RegisterIndex, map, &flat);
}

static HRESULT WINAPI table_defaults(ID3DXConstantTable *iface, IDirect3DDevice9 *device)
{
	const table *const self = (table *)iface;
	if (!device)
		return D3DERR_INVALIDCALL;
	register_run *const run = ALLOC(sizeof *run);
	if (!run)
		return E_OUTOFMEMORY;
	run->target.device = device;
	run->pixel = self->pixel;
	for (UINT index = 0; index < self->desc.Constants; ++index) {
		/* The defaults lie as the registers do. */
		const D3DXCONSTANT_DESC *const desc = &self->nodes[index].desc;
		const DWORD *const values = desc->DefaultValue;
		if (values && desc->RegisterSet != D3DXRS_SAMPLER)
			for (UINT each = 0; each < desc->RegisterCount; ++each)
				put_register(run, desc->RegisterSet, desc->RegisterIndex + each, values + (desc->RegisterSet == D3DXRS_BOOL ? each : each * 4));
	}
	send_registers(run);
	const HRESULT result = run->result;
	FREE(run);
	return result;
}

static HRESULT WINAPI table_set_value(ID3DXConstantTable *iface, IDirect3DDevice9 *device, D3DXHANDLE handle, const void *data, UINT size)
{
	const constant *const own = known((table *)iface, handle);
	if (!own || !data)
		return D3DERR_INVALIDCALL;
	if (own->desc.RegisterSet == D3DXRS_SAMPLER)
		return D3D_OK;
	return size < own->desc.Bytes ? D3DERR_INVALIDCALL : set_values(iface, device, handle, VALUES_OWN, data, NULL, size / 4);
}

static HRESULT WINAPI table_set_bool(ID3DXConstantTable *iface, IDirect3DDevice9 *device, D3DXHANDLE handle, BOOL value)
{
	return set_values(iface, device, handle, VALUES_BOOL, &value, NULL, 1);
}

static HRESULT WINAPI table_set_bools(ID3DXConstantTable *iface, IDirect3DDevice9 *device, D3DXHANDLE handle, const BOOL *values, UINT count)
{
	return set_values(iface, device, handle, VALUES_BOOL, values, NULL, count);
}

static HRESULT WINAPI table_set_int(ID3DXConstantTable *iface, IDirect3DDevice9 *device, D3DXHANDLE handle, INT value)
{
	return set_values(iface, device, handle, VALUES_INT, &value, NULL, 1);
}

static HRESULT WINAPI table_set_ints(ID3DXConstantTable *iface, IDirect3DDevice9 *device, D3DXHANDLE handle, const INT *values, UINT count)
{
	return set_values(iface, device, handle, VALUES_INT, values, NULL, count);
}

static HRESULT WINAPI table_set_float(ID3DXConstantTable *iface, IDirect3DDevice9 *device, D3DXHANDLE handle, float value)
{
	return set_values(iface, device, handle, VALUES_FLOAT, &value, NULL, 1);
}

static HRESULT WINAPI table_set_floats(ID3DXConstantTable *iface, IDirect3DDevice9 *device, D3DXHANDLE handle, const float *values, UINT count)
{
	return set_values(iface, device, handle, VALUES_FLOAT, values, NULL, count);
}

static HRESULT WINAPI table_set_vector(ID3DXConstantTable *iface, IDirect3DDevice9 *device, D3DXHANDLE handle, const D3DXVECTOR4 *value)
{
	return set_values(iface, device, handle, VALUES_VECTOR, value, NULL, 1);
}

static HRESULT WINAPI table_set_vectors(ID3DXConstantTable *iface, IDirect3DDevice9 *device, D3DXHANDLE handle, const D3DXVECTOR4 *values, UINT count)
{
	return set_values(iface, device, handle, VALUES_VECTOR, values, NULL, count);
}

static HRESULT WINAPI table_set_matrix(ID3DXConstantTable *iface, IDirect3DDevice9 *device, D3DXHANDLE handle, const D3DXMATRIX *value)
{
	return set_values(iface, device, handle, VALUES_MATRIX, value, NULL, 1);
}

static HRESULT WINAPI table_set_matrices(ID3DXConstantTable *iface, IDirect3DDevice9 *device, D3DXHANDLE handle, const D3DXMATRIX *values, UINT count)
{
	return set_values(iface, device, handle, VALUES_MATRIX, values, NULL, count);
}

static HRESULT WINAPI table_set_matrix_pointers(ID3DXConstantTable *iface, IDirect3DDevice9 *device, D3DXHANDLE handle, const D3DXMATRIX **values, UINT count)
{
	return set_values(iface, device, handle, VALUES_MATRIX, NULL, values, count);
}

static HRESULT WINAPI table_set_transposed(ID3DXConstantTable *iface, IDirect3DDevice9 *device, D3DXHANDLE handle, const D3DXMATRIX *value)
{
	return set_values(iface, device, handle, VALUES_TRANSPOSED, value, NULL, 1);
}

static HRESULT WINAPI table_set_transposed_array(ID3DXConstantTable *iface, IDirect3DDevice9 *device, D3DXHANDLE handle, const D3DXMATRIX *values, UINT count)
{
	return set_values(iface, device, handle, VALUES_TRANSPOSED, values, NULL, count);
}

static HRESULT WINAPI table_set_transposed_pointers(ID3DXConstantTable *iface, IDirect3DDevice9 *device, D3DXHANDLE handle, const D3DXMATRIX **values, UINT count)
{
	return set_values(iface, device, handle, VALUES_TRANSPOSED, NULL, values, count);
}

/* ---- reading the table ---- */

static const D3DXSHADER_TYPEINFO *type_at(const table *self, DWORD offset)
{
	return offset + sizeof(D3DXSHADER_TYPEINFO) <= self->size ? (const void *)(self->data + offset) : NULL;
}

/* A text that goes on past the end of the table stops there: the copy has a zero behind it. */
static const char *text_at(const table *self, DWORD offset)
{
	return offset < self->size ? (const char *)self->data + offset : NULL;
}

/* How many nodes stand below one of this type; 0 for a table that is not sound. */
static UINT count_nodes(const table *self, DWORD offset, UINT depth, BOOL element)
{
	const D3DXSHADER_TYPEINFO *const type = type_at(self, offset);
	UINT total = 1;
	if (!type || depth > 16)
		return 0;
	if (type->Elements > 1 && !element) {
		const UINT each = count_nodes(self, offset, depth + 1, TRUE);
		return each && type->Elements < 65536 / each ? 1 + type->Elements * each : 0;
	}
	if (type->Class == D3DXPC_STRUCT) {
		const D3DXSHADER_STRUCTMEMBERINFO *const members = (const void *)(self->data + type->StructMemberInfo);
		if (type->StructMemberInfo + type->StructMembers * sizeof *members > self->size)
			return 0;
		for (UINT index = 0; index < type->StructMembers; ++index) {
			const UINT each = count_nodes(self, members[index].TypeInfo, depth + 1, FALSE);
			if (!each || total + each > 65536)
				return 0;
			total += each;
		}
	}
	return total;
}

/* Fills a node and those below it, which are taken from `next`; the registers go from `index` on, up to `end`. */
static void fill_node(const table *self, constant *own, constant **next, const char *name, DWORD offset, D3DXREGISTER_SET set, UINT *index, UINT end, BOOL element)
{
	const D3DXSHADER_TYPEINFO *const type = type_at(self, offset);
	D3DXCONSTANT_DESC *const desc = &own->desc;
	const UINT start = *index;
	desc->Name = name;
	desc->RegisterSet = set;
	desc->RegisterIndex = start;
	desc->Class = type->Class;
	desc->Type = type->Type;
	desc->Rows = type->Rows;
	desc->Columns = type->Columns;
	desc->Elements = element ? 1 : MAX(type->Elements, 1);
	desc->StructMembers = type->StructMembers;
	if (type->Elements > 1 && !element) {
		own->elements = *next;
		*next += type->Elements;
		for (UINT each = 0; each < type->Elements; ++each) {
			fill_node(self, &own->elements[each], next, name, offset, set, index, end, TRUE);
			desc->Bytes += own->elements[each].desc.Bytes;
		}
		own->members = own->elements->members;
	} else if (type->Class == D3DXPC_STRUCT) {
		const D3DXSHADER_STRUCTMEMBERINFO *const members = (const void *)(self->data + type->StructMemberInfo);
		own->members = *next;
		*next += type->StructMembers;
		for (UINT each = 0; each < type->StructMembers; ++each) {
			fill_node(self, &own->members[each], next, text_at(self, members[each].Name), members[each].TypeInfo, set, index, end, FALSE);
			desc->Bytes += own->members[each].desc.Bytes;
		}
	} else {
		UINT registers = 1;
		if (type->Class != D3DXPC_OBJECT && set == D3DXRS_BOOL)
			registers = type->Rows * type->Columns;
		else if (type->Class == D3DXPC_MATRIX_ROWS)
			registers = type->Rows;
		else if (type->Class == D3DXPC_MATRIX_COLUMNS)
			registers = type->Columns;
		desc->Bytes = 4 * type->Rows * type->Columns;
		*index = MIN(start + registers, end);
	}
	desc->RegisterCount = *index - start;
}

HRESULT read_table(const void *data, UINT size, ID3DXConstantTable **out)
{
	static ID3DXConstantTableVtbl methods = {table_query, table_add, table_release, table_pointer, table_size, table_desc, table_constant_desc,
		table_sampler, table_constant, table_constant_by_name, table_element, table_defaults, table_set_value, table_set_bool, table_set_bools,
		table_set_int, table_set_ints, table_set_float, table_set_floats, table_set_vector, table_set_vectors, table_set_matrix, table_set_matrices,
		table_set_matrix_pointers, table_set_transposed, table_set_transposed_array, table_set_transposed_pointers};
	HRESULT result;
	*out = NULL;
	if (size < sizeof(D3DXSHADER_CONSTANTTABLE))
		return D3DXERR_INVALIDDATA;
	table *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->data = ALLOC(size + 1);
	if (self->data)
		memcpy(self->data, data, size);
	self->size = size;
	const D3DXSHADER_CONSTANTTABLE *const head = (const void *)self->data;
	const D3DXSHADER_CONSTANTINFO *const constants = (const void *)(self->data + (head ? head->ConstantInfo : 0));
	result = self->data ? D3D_OK : E_OUTOFMEMORY;
	if (SUCCEEDED(result) && (head->Size != sizeof *head || head->Constants > size / sizeof *constants ||
		head->ConstantInfo + head->Constants * sizeof *constants > size || !text_at(self, head->Creator)))
		result = D3DXERR_INVALIDDATA;
	for (UINT index = 0; SUCCEEDED(result) && index < head->Constants; ++index) {
		const UINT below = count_nodes(self, constants[index].TypeInfo, 0, FALSE);
		if (!below || !text_at(self, constants[index].Name))
			result = D3DXERR_INVALIDDATA;
		self->node_count += below;
	}
	if (SUCCEEDED(result) && !(self->nodes = ALLOC(MAX(self->node_count, 1) * sizeof *self->nodes)))
		result = E_OUTOFMEMORY;
	if (FAILED(result)) {
		table_free(self);
		return result;
	}
	constant *next = self->nodes + head->Constants;
	for (UINT index = 0; index < head->Constants; ++index) {
		const D3DXSHADER_CONSTANTINFO *const info = &constants[index];
		UINT place = info->RegisterIndex;
		fill_node(self, &self->nodes[index], &next, text_at(self, info->Name), info->TypeInfo, info->RegisterSet, &place,
			info->RegisterIndex + info->RegisterCount, FALSE);
		self->nodes[index].desc.RegisterCount = info->RegisterCount;
		if (info->DefaultValue && info->DefaultValue + info->RegisterCount * (info->RegisterSet == D3DXRS_BOOL ? 4u : 16u) <= size)
			self->nodes[index].desc.DefaultValue = self->data + info->DefaultValue;
	}
	self->desc.Creator = text_at(self, head->Creator);
	self->desc.Version = head->Version;
	self->desc.Constants = head->Constants;
	self->pixel = head->Version >> 16 == 0xffff;
	self->ID3DXConstantTable_iface.lpVtbl = &methods;
	self->references = 1;
	*out = &self->ID3DXConstantTable_iface;
	return D3D_OK;
}

HRESULT WINAPI D3DXGetShaderConstantTableEx(const DWORD *code, DWORD flags, ID3DXConstantTable **out)
{
	const void *data;
	UINT size;
	(void)flags;
	if (!code || !out)
		return D3DERR_INVALIDCALL;
	*out = NULL;
	return D3DXFindShaderComment(code, TABLE_TAG, &data, &size) == D3D_OK ? read_table(data, size, out) : D3DXERR_INVALIDDATA;
}

HRESULT WINAPI D3DXGetShaderConstantTable(const DWORD *code, ID3DXConstantTable **out)
{
	return D3DXGetShaderConstantTableEx(code, 0, out);
}
