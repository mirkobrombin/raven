/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Vertex declarations and the older codes for them, and the values a declaration describes. */
#include "mesh.h"

static const BYTE sizes[] = {4, 8, 12, 16, 4, 4, 4, 8, 4, 4, 8, 4, 8, 4, 4, 4, 8};

UINT element_size(BYTE type)
{
	return type < COUNT(sizes) ? sizes[type] : 0;
}

void read_element(const void *from, BYTE type, D3DXVECTOR4 *out)
{
	const float *const numbers = from;
	const BYTE *const bytes = from;
	const SHORT *const shorts = from;
	const WORD *const words = from;
	const DWORD bits = *(const DWORD *)from;
	*out = (D3DXVECTOR4){0, 0, 0, 1};
	switch (type) {
	case D3DDECLTYPE_FLOAT4: out->w = numbers[3]; /* fall through */
	case D3DDECLTYPE_FLOAT3: out->z = numbers[2]; /* fall through */
	case D3DDECLTYPE_FLOAT2: out->y = numbers[1]; /* fall through */
	case D3DDECLTYPE_FLOAT1: out->x = numbers[0]; break;
	case D3DDECLTYPE_D3DCOLOR: *out = (D3DXVECTOR4){bytes[2] / 255.0f, bytes[1] / 255.0f, bytes[0] / 255.0f, bytes[3] / 255.0f}; break;
	case D3DDECLTYPE_UBYTE4: *out = (D3DXVECTOR4){bytes[0], bytes[1], bytes[2], bytes[3]}; break;
	case D3DDECLTYPE_UBYTE4N: *out = (D3DXVECTOR4){bytes[0] / 255.0f, bytes[1] / 255.0f, bytes[2] / 255.0f, bytes[3] / 255.0f}; break;
	case D3DDECLTYPE_SHORT4: out->z = shorts[2]; out->w = shorts[3]; /* fall through */
	case D3DDECLTYPE_SHORT2: out->x = shorts[0]; out->y = shorts[1]; break;
	case D3DDECLTYPE_SHORT4N: out->z = shorts[2] / 32767.0f; out->w = shorts[3] / 32767.0f; /* fall through */
	case D3DDECLTYPE_SHORT2N: out->x = shorts[0] / 32767.0f; out->y = shorts[1] / 32767.0f; break;
	case D3DDECLTYPE_USHORT4N: out->z = words[2] / 65535.0f; out->w = words[3] / 65535.0f; /* fall through */
	case D3DDECLTYPE_USHORT2N: out->x = words[0] / 65535.0f; out->y = words[1] / 65535.0f; break;
	case D3DDECLTYPE_UDEC3: out->x = (float)(bits & 1023); out->y = (float)(bits >> 10 & 1023); out->z = (float)(bits >> 20 & 1023); break;
	case D3DDECLTYPE_DEC3N:
		out->x = (float)((INT)(bits << 22) >> 22) / 511.0f;
		out->y = (float)((INT)(bits << 12) >> 22) / 511.0f;
		out->z = (float)((INT)(bits << 2) >> 22) / 511.0f;
		break;
	case D3DDECLTYPE_FLOAT16_4: D3DXFloat16To32Array(&out->x, from, 4); break;
	case D3DDECLTYPE_FLOAT16_2: D3DXFloat16To32Array(&out->x, from, 2); break;
	}
}

static INT scaled(float value, float lowest, float scale)
{
	const float held = MIN(MAX(value, lowest), 1.0f) * scale;
	return (INT)(held < 0 ? held - 0.5f : held + 0.5f);
}

void write_element(void *to, BYTE type, const D3DXVECTOR4 *value)
{
	const float *const from = &value->x;
	const UINT count = type <= D3DDECLTYPE_FLOAT4 ? type + 1u : 0;
	BYTE *const bytes = to;
	SHORT *const shorts = to;
	WORD *const words = to;
	switch (type) {
	case D3DDECLTYPE_FLOAT1:
	case D3DDECLTYPE_FLOAT2:
	case D3DDECLTYPE_FLOAT3:
	case D3DDECLTYPE_FLOAT4: memcpy(to, from, count * sizeof *from); break;
	case D3DDECLTYPE_D3DCOLOR:
		for (UINT part = 0; part < 4; ++part)
			bytes[part < 3 ? 2 - part : 3] = (BYTE)scaled(from[part], 0, 255);
		break;
	case D3DDECLTYPE_UBYTE4:
		for (UINT part = 0; part < 4; ++part)
			bytes[part] = (BYTE)MIN(MAX(from[part], 0.0f), 255.0f);
		break;
	case D3DDECLTYPE_UBYTE4N:
		for (UINT part = 0; part < 4; ++part)
			bytes[part] = (BYTE)scaled(from[part], 0, 255);
		break;
	case D3DDECLTYPE_SHORT2:
	case D3DDECLTYPE_SHORT4:
		for (UINT part = 0; part < sizes[type] / 2u; ++part)
			shorts[part] = (SHORT)MIN(MAX(from[part], -32768.0f), 32767.0f);
		break;
	case D3DDECLTYPE_SHORT2N:
	case D3DDECLTYPE_SHORT4N:
		for (UINT part = 0; part < sizes[type] / 2u; ++part)
			shorts[part] = (SHORT)scaled(from[part], -1, 32767);
		break;
	case D3DDECLTYPE_USHORT2N:
	case D3DDECLTYPE_USHORT4N:
		for (UINT part = 0; part < sizes[type] / 2u; ++part)
			words[part] = (WORD)scaled(from[part], 0, 65535);
		break;
	case D3DDECLTYPE_UDEC3:
	case D3DDECLTYPE_DEC3N: {
		DWORD bits = 0;
		for (UINT part = 0; part < 3; ++part)
			bits |= ((DWORD)(type == D3DDECLTYPE_UDEC3 ? (INT)MIN(MAX(from[part], 0.0f), 1023.0f) : scaled(from[part], -1, 511)) & 1023) << 10 * part;
		*(DWORD *)to = bits;
		break;
	}
	case D3DDECLTYPE_FLOAT16_2: D3DXFloat32To16Array(to, from, 2); break;
	case D3DDECLTYPE_FLOAT16_4: D3DXFloat32To16Array(to, from, 4); break;
	}
}

const D3DVERTEXELEMENT9 *find_element(const D3DVERTEXELEMENT9 *list, BYTE usage, BYTE index)
{
	for (; list->Stream != 0xff; ++list)
		if (list->Usage == usage && list->UsageIndex == index)
			return list;
	return NULL;
}

UINT WINAPI D3DXGetDeclLength(const D3DVERTEXELEMENT9 *list)
{
	UINT count = 0;
	while (list[count].Stream != 0xff)
		++count;
	return count;
}

UINT WINAPI D3DXGetDeclVertexSize(const D3DVERTEXELEMENT9 *list, DWORD stream)
{
	UINT size = 0;
	if (!list)
		return 0;
	for (; list->Stream != 0xff; ++list)
		if (list->Stream == stream)
			size = MAX(size, list->Offset + element_size(list->Type));
	return size;
}

/* How many weights a code of a position has after it, the one that holds the indices of the matrices among them. */
static UINT weight_count(DWORD fvf)
{
	const DWORD position = fvf & D3DFVF_POSITION_MASK;
	return position >= D3DFVF_XYZB1 && position <= D3DFVF_XYZB5 ? (position - D3DFVF_XYZB1) / 2 + 1 : 0;
}

UINT WINAPI D3DXGetFVFVertexSize(DWORD fvf)
{
	const DWORD position = fvf & D3DFVF_POSITION_MASK;
	UINT size = position == D3DFVF_XYZRHW || position == D3DFVF_XYZW ? 16 : position ? 12 + 4 * weight_count(fvf) : 0;
	size += (fvf & D3DFVF_NORMAL ? 12 : 0) + (fvf & D3DFVF_PSIZE ? 4 : 0) + (fvf & D3DFVF_DIFFUSE ? 4 : 0) + (fvf & D3DFVF_SPECULAR ? 4 : 0);
	for (UINT index = 0; index < (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT; ++index) {
		static const BYTE coordinates[] = {8, 12, 16, 4};
		size += coordinates[fvf >> (16 + 2 * index) & 3];
	}
	return size;
}

static void append(D3DVERTEXELEMENT9 **at, UINT *offset, BYTE type, BYTE usage, BYTE index)
{
	*(*at)++ = (D3DVERTEXELEMENT9){0, (WORD)*offset, type, D3DDECLMETHOD_DEFAULT, usage, index};
	*offset += element_size(type);
}

HRESULT WINAPI D3DXDeclaratorFromFVF(DWORD fvf, D3DVERTEXELEMENT9 out[MAX_FVF_DECL_SIZE])
{
	static const D3DVERTEXELEMENT9 end = D3DDECL_END();
	const DWORD position = fvf & D3DFVF_POSITION_MASK;
	const UINT coordinates = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
	const BOOL indexed = (fvf & (D3DFVF_LASTBETA_UBYTE4 | D3DFVF_LASTBETA_D3DCOLOR)) != 0;
	UINT weights = weight_count(fvf), offset = 0;
	D3DVERTEXELEMENT9 *at = out;
	if (!out || fvf & (D3DFVF_RESERVED0 | D3DFVF_RESERVED2) || coordinates > 8 || (weights == 5 && !indexed))
		return D3DERR_INVALIDCALL;
	if (position)
		append(&at, &offset, position == D3DFVF_XYZRHW || position == D3DFVF_XYZW ? D3DDECLTYPE_FLOAT4 : D3DDECLTYPE_FLOAT3,
			position == D3DFVF_XYZRHW ? D3DDECLUSAGE_POSITIONT : D3DDECLUSAGE_POSITION, 0);
	if (weights && indexed)
		--weights;
	if (weights)
		append(&at, &offset, (BYTE)(D3DDECLTYPE_FLOAT1 + weights - 1), D3DDECLUSAGE_BLENDWEIGHT, 0);
	if (weight_count(fvf) && indexed)
		append(&at, &offset, fvf & D3DFVF_LASTBETA_UBYTE4 ? D3DDECLTYPE_UBYTE4 : D3DDECLTYPE_D3DCOLOR, D3DDECLUSAGE_BLENDINDICES, 0);
	if (fvf & D3DFVF_NORMAL)
		append(&at, &offset, D3DDECLTYPE_FLOAT3, D3DDECLUSAGE_NORMAL, 0);
	if (fvf & D3DFVF_PSIZE)
		append(&at, &offset, D3DDECLTYPE_FLOAT1, D3DDECLUSAGE_PSIZE, 0);
	if (fvf & D3DFVF_DIFFUSE)
		append(&at, &offset, D3DDECLTYPE_D3DCOLOR, D3DDECLUSAGE_COLOR, 0);
	if (fvf & D3DFVF_SPECULAR)
		append(&at, &offset, D3DDECLTYPE_D3DCOLOR, D3DDECLUSAGE_COLOR, 1);
	for (UINT index = 0; index < coordinates; ++index) {
		static const BYTE types[] = {D3DDECLTYPE_FLOAT2, D3DDECLTYPE_FLOAT3, D3DDECLTYPE_FLOAT4, D3DDECLTYPE_FLOAT1};
		append(&at, &offset, types[fvf >> (16 + 2 * index) & 3], D3DDECLUSAGE_TEXCOORD, (BYTE)index);
	}
	*at = end;
	return D3D_OK;
}

/* The code that has the values of a declaration, when its own declaration is the same one. */
HRESULT WINAPI D3DXFVFFromDeclarator(const D3DVERTEXELEMENT9 *list, DWORD *out)
{
	static const BYTE coordinates[] = {3, 0, 1, 2};
	D3DVERTEXELEMENT9 again[MAX_FVF_DECL_SIZE];
	DWORD fvf = 0;
	if (!list || !out)
		return D3DERR_INVALIDCALL;
	*out = 0;
	const UINT count = D3DXGetDeclLength(list);
	const D3DVERTEXELEMENT9 *const weights = find_element(list, D3DDECLUSAGE_BLENDWEIGHT, 0), *const indices = find_element(list, D3DDECLUSAGE_BLENDINDICES, 0);
	const UINT weighted = (weights && weights->Type <= D3DDECLTYPE_FLOAT4 ? weights->Type + 1u : 0) + (indices ? 1 : 0);
	if (indices)
		fvf |= indices->Type == D3DDECLTYPE_UBYTE4 ? D3DFVF_LASTBETA_UBYTE4 : D3DFVF_LASTBETA_D3DCOLOR;
	for (UINT index = 0; index < count; ++index) {
		const D3DVERTEXELEMENT9 *const own = &list[index];
		switch (own->Usage) {
		case D3DDECLUSAGE_POSITION:
			if (own->Type != D3DDECLTYPE_FLOAT3)
				return D3DERR_INVALIDCALL;
			fvf |= weighted ? D3DFVF_XYZB1 + 2 * (weighted - 1) : D3DFVF_XYZ;
			break;
		case D3DDECLUSAGE_POSITIONT: fvf |= D3DFVF_XYZRHW; break;
		case D3DDECLUSAGE_BLENDWEIGHT:
		case D3DDECLUSAGE_BLENDINDICES: break;
		case D3DDECLUSAGE_NORMAL: fvf |= D3DFVF_NORMAL; break;
		case D3DDECLUSAGE_PSIZE: fvf |= D3DFVF_PSIZE; break;
		case D3DDECLUSAGE_COLOR: fvf |= own->UsageIndex ? D3DFVF_SPECULAR : D3DFVF_DIFFUSE; break;
		case D3DDECLUSAGE_TEXCOORD:
			if (own->UsageIndex > 7 || own->Type > D3DDECLTYPE_FLOAT4)
				return D3DERR_INVALIDCALL;
			fvf = (fvf & ~(DWORD)D3DFVF_TEXCOUNT_MASK) | MAX((fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT, own->UsageIndex + 1u) << D3DFVF_TEXCOUNT_SHIFT |
				(DWORD)coordinates[own->Type] << (16 + 2 * own->UsageIndex);
			break;
		default: return D3DERR_INVALIDCALL;
		}
	}
	if (count >= MAX_FVF_DECL_SIZE || FAILED(D3DXDeclaratorFromFVF(fvf, again)) || D3DXGetDeclLength(again) != count || memcmp(again, list, count * sizeof *list))
		return D3DERR_INVALIDCALL;
	*out = fvf;
	return D3D_OK;
}

/* What the fixed pipeline makes of vertices of a declaration: the values it knows, in the order of a transformed vertex. */
HRESULT WINAPI D3DXGenerateOutputDecl(D3DVERTEXELEMENT9 *out, const D3DVERTEXELEMENT9 *in)
{
	static const D3DVERTEXELEMENT9 end = D3DDECL_END();
	UINT offset = 0;
	if (!out || !in)
		return D3DERR_INVALIDCALL;
	if (!find_element(in, D3DDECLUSAGE_POSITION, 0) && !find_element(in, D3DDECLUSAGE_POSITIONT, 0))
		return D3DERR_INVALIDCALL;
	append(&out, &offset, D3DDECLTYPE_FLOAT4, D3DDECLUSAGE_POSITIONT, 0);
	for (; in->Stream != 0xff; ++in)
		if (in->Usage == D3DDECLUSAGE_PSIZE || in->Usage == D3DDECLUSAGE_COLOR || in->Usage == D3DDECLUSAGE_TEXCOORD)
			append(&out, &offset, in->Type, in->Usage, in->UsageIndex);
	*out = end;
	return D3D_OK;
}
