/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Sprites of Direct3D 10: each piece is one point of the buffer, and the geometry shader makes a rectangle of it. */
#include "helper.h"

#if DIRECT3D == 10
#include <d3dcompiler.h>
#include <stdlib.h>

#include "drawing.h"

/* Between Begin and the drawing the program sees its own blending, depth and rasterizer: nothing here ever sets them. */
static const char source[] =
	"cbuffer camera { row_major float4x4 seen; };\n"
	"struct piece { float4 right : A, up : B, depth : C, at : D, part : E, color : F; uint layer : G; };\n"
	"struct corner { float4 place : SV_Position; float4 color : F; float3 at : E; };\n"
	"piece vertex(piece one) { return one; }\n"
	"[maxvertexcount(4)] void geometry(point piece one[1], inout TriangleStream<corner> made)\n"
	"{\n"
	"	for (uint index = 0; index < 4; ++index) {\n"
	"		const float2 side = float2(index & 1, index >> 1);\n"
	"		corner next;\n"
	"		next.place = mul(one[0].right * (side.x - 0.5) + one[0].up * (0.5 - side.y) + one[0].at, seen);\n"
	"		next.color = one[0].color;\n"
	"		next.at = float3(one[0].part.xy + one[0].part.zw * side, one[0].layer);\n"
	"		made.Append(next);\n"
	"	}\n"
	"}\n"
	"SamplerState smooth;\n"
	"Texture2D flat_picture : register(t0);\n"
	"Texture2DArray layered_picture : register(t0);\n"
	"float4 flat_pixel(corner from) : SV_Target { return flat_picture.Sample(smooth, from.at.xy) * from.color; }\n"
	"float4 layered_pixel(corner from) : SV_Target { return layered_picture.Sample(smooth, from.at) * from.color; }\n";

enum { SHADERS = 4, USUAL_PIECES = 4096, MOST_PIECES = 1 << 16 };

typedef struct {
	float world[16], part[4], color[4];
	UINT layer;
} vertex;

typedef struct {
	sprite_piece own;
	float depth;
	UINT order;
} piece;

/* What Begin and the drawing change on the device, kept for a program that asked for it. */
typedef struct {
	D3D10_PRIMITIVE_TOPOLOGY topology;
	ID3D10InputLayout *layout;
	ID3D10Buffer *input, *constants;
	UINT stride, offset;
	ID3D10VertexShader *vertex;
	ID3D10GeometryShader *geometry;
	ID3D10PixelShader *pixel;
	ID3D10SamplerState *sampler;
	ID3D10ShaderResourceView *view;
} device_state;

typedef struct {
	ID3DX10Sprite ID3DX10Sprite_iface;
	LONG references;
	ID3D10Device *device;
	ID3D10VertexShader *vertex;
	ID3D10GeometryShader *geometry;
	ID3D10PixelShader *flat, *layered;
	ID3D10InputLayout *layout;
	ID3D10SamplerState *sampler;
	ID3D10Buffer *input, *constants;
	UINT capacity, used;
	D3DXMATRIX view, projection;
	UINT flags;
	BOOL begun;
	device_state before;
	piece *pieces;
	UINT count, room;
} sprite;

/* The code of the shaders is the same for every sprite of the program. */
static INIT_ONCE compiled = INIT_ONCE_STATIC_INIT;
static ID3D10Blob *codes[SHADERS];

static BOOL CALLBACK compile_shaders(INIT_ONCE *once, void *argument, void **context)
{
	static const char *const entries[SHADERS][2] = {{"vertex", "vs_4_0"}, {"geometry", "gs_4_0"}, {"flat_pixel", "ps_4_0"}, {"layered_pixel", "ps_4_0"}};
	(void)once;
	(void)argument;
	(void)context;
	for (int index = 0; index < SHADERS; ++index)
		if (FAILED(D3DCompile(source, sizeof source - 1, NULL, NULL, NULL, entries[index][0], entries[index][1], 0, 0, &codes[index], NULL))) {
			while (index--) {
				CALL(codes[index], Release);
				codes[index] = NULL;
			}
			return FALSE;
		}
	return TRUE;
}

#define LET_GO(object) ((object) ? (void)CALL(object, Release) : (void)0)

static void forget_pieces(sprite *self)
{
	for (UINT index = 0; index < self->count; ++index)
		if (self->flags & SPRITE_ADDREF_TEXTURES)
			LET_GO(self->pieces[index].own.pTexture);
	self->count = 0;
}

static void forget_state(device_state *state)
{
	LET_GO(state->layout);
	LET_GO(state->input);
	LET_GO(state->constants);
	LET_GO(state->vertex);
	LET_GO(state->geometry);
	LET_GO(state->pixel);
	LET_GO(state->sampler);
	LET_GO(state->view);
	memset(state, 0, sizeof *state);
}

static void sprite_free(sprite *self)
{
	forget_pieces(self);
	forget_state(&self->before);
	LET_GO(self->vertex);
	LET_GO(self->geometry);
	LET_GO(self->flat);
	LET_GO(self->layered);
	LET_GO(self->layout);
	LET_GO(self->sampler);
	LET_GO(self->input);
	LET_GO(self->constants);
	CALL(self->device, Release);
	FREE(self->pieces);
	FREE(self);
}
COUNTED(sprite, sprite, ID3DX10Sprite)

static void keep_state(ID3D10Device *device, device_state *state)
{
	CALL(device, IAGetPrimitiveTopology, &state->topology);
	CALL(device, IAGetInputLayout, &state->layout);
	CALL(device, IAGetVertexBuffers, 0, 1, &state->input, &state->stride, &state->offset);
	CALL(device, GSGetConstantBuffers, 0, 1, &state->constants);
	CALL(device, VSGetShader, &state->vertex);
	CALL(device, GSGetShader, &state->geometry);
	CALL(device, PSGetShader, &state->pixel);
	CALL(device, PSGetSamplers, 0, 1, &state->sampler);
	CALL(device, PSGetShaderResources, 0, 1, &state->view);
}

static void put_back_state(ID3D10Device *device, device_state *state)
{
	CALL(device, IASetPrimitiveTopology, state->topology);
	CALL(device, IASetInputLayout, state->layout);
	CALL(device, IASetVertexBuffers, 0, 1, &state->input, &state->stride, &state->offset);
	CALL(device, GSSetConstantBuffers, 0, 1, &state->constants);
	CALL(device, VSSetShader, state->vertex);
	CALL(device, GSSetShader, state->geometry);
	CALL(device, PSSetShader, state->pixel);
	CALL(device, PSSetSamplers, 0, 1, &state->sampler);
	CALL(device, PSSetShaderResources, 0, 1, &state->view);
	forget_state(state);
}

static HRESULT WINAPI sprite_begin(ID3DX10Sprite *iface, UINT flags)
{
	static const UINT stride = sizeof(vertex), offset = 0;
	sprite *const self = (sprite *)iface;
	if (flags >= SPRITE_ADDREF_TEXTURES << 1)
		return E_INVALIDARG;
	if (self->begun)
		return E_FAIL;
	self->flags = flags;
	self->begun = TRUE;
	if (flags & SPRITE_SAVE_STATE)
		keep_state(self->device, &self->before);
	CALL(self->device, IASetPrimitiveTopology, D3D10_PRIMITIVE_TOPOLOGY_POINTLIST);
	CALL(self->device, IASetInputLayout, self->layout);
	CALL(self->device, IASetVertexBuffers, 0, 1, &self->input, &stride, &offset);
	return S_OK;
}

static HRESULT WINAPI sprite_draw(ID3DX10Sprite *iface, sprite_piece *pieces, UINT count)
{
	sprite *const self = (sprite *)iface;
	if (!self->begun || !pieces || count > 0x7fffffff - self->count)
		return E_FAIL;
	if (self->count + count > self->room) {
		const UINT room = MAX(self->count + count, MAX(self->room * 2, 32));
		piece *const more = grow(self->pieces, room * sizeof *more);
		if (!more)
			return E_OUTOFMEMORY;
		self->pieces = more;
		self->room = room;
	}
	for (UINT index = 0; index < count; ++index) {
		piece *const own = &self->pieces[self->count];
		const float *const at = pieces[index].matWorld.m[3];
		own->own = pieces[index];
		own->depth = at[0] * self->view.m[0][2] + at[1] * self->view.m[1][2] + at[2] * self->view.m[2][2] + self->view.m[3][2];
		own->order = self->count++;
		if (self->flags & SPRITE_ADDREF_TEXTURES && own->own.pTexture)
			CALL(own->own.pTexture, AddRef);
	}
	return S_OK;
}

static int in_order(void *context, const void *first, const void *second)
{
	const UINT flags = *(const UINT *)context;
	const piece *const a = first, *const b = second;
	if (flags & (SPRITE_BACK_TO_FRONT | SPRITE_FRONT_TO_BACK) && a->depth != b->depth)
		return (a->depth > b->depth) == ((flags & SPRITE_FRONT_TO_BACK) != 0) ? 1 : -1;
	if (flags & SPRITE_SORT_TEXTURE && a->own.pTexture != b->own.pTexture)
		return a->own.pTexture > b->own.pTexture ? 1 : -1;
	return a->order > b->order ? 1 : -1;
}

static void set_shaders(sprite *self)
{
	D3DXMATRIX seen;
	void *constants;
	D3DXMatrixMultiply(&seen, &self->view, &self->projection);
	if (SUCCEEDED(CALL(self->constants, Map, D3D10_MAP_WRITE_DISCARD, 0, &constants))) {
		memcpy(constants, &seen, sizeof seen);
		CALL(self->constants, Unmap);
	}
	CALL(self->device, VSSetShader, self->vertex);
	CALL(self->device, GSSetShader, self->geometry);
	CALL(self->device, GSSetConstantBuffers, 0, 1, &self->constants);
	CALL(self->device, PSSetSamplers, 0, 1, &self->sampler);
}

/* As many pieces as fit the buffer, and one call for each run of the same texture. */
static HRESULT draw_pieces(sprite *self, const BYTE *pieces, UINT stride, UINT count)
{
#define PIECE(index) ((const sprite_piece *)(pieces + (size_t)(index) * stride))
	if (!count)
		return S_OK;
	set_shaders(self);
	for (UINT first = 0; first < count;) {
		void *mapped;
		if (self->used == self->capacity)
			self->used = 0;
		const UINT fitting = MIN(count - first, self->capacity - self->used), start = self->used;
		const HRESULT result = CALL(self->input, Map, start ? D3D10_MAP_WRITE_NO_OVERWRITE : D3D10_MAP_WRITE_DISCARD, 0, &mapped);
		if (FAILED(result))
			return result;
		vertex *const vertices = (vertex *)mapped + start;
		for (UINT index = 0; index < fitting; ++index) {
			const sprite_piece *const from = PIECE(first + index);
			memcpy(vertices[index].world, &from->matWorld, sizeof vertices[index].world);
			memcpy(vertices[index].part, &from->TexCoord, sizeof from->TexCoord);
			memcpy(vertices[index].part + 2, &from->TexSize, sizeof from->TexSize);
			memcpy(vertices[index].color, &from->ColorModulate, sizeof vertices[index].color);
			vertices[index].layer = from->TextureIndex;
		}
		CALL(self->input, Unmap);
		self->used += fitting;
		for (UINT from = 0, to; from < fitting; from = to) {
			ID3D10ShaderResourceView *const view = PIECE(first + from)->pTexture;
			D3D10_SHADER_RESOURCE_VIEW_DESC desc = {.ViewDimension = D3D10_SRV_DIMENSION_TEXTURE2D};
			for (to = from + 1; to < fitting && PIECE(first + to)->pTexture == view; ++to) {
			}
			if (view)
				CALL(view, GetDesc, &desc);
			CALL(self->device, PSSetShader, desc.ViewDimension == D3D10_SRV_DIMENSION_TEXTURE2DARRAY ? self->layered : self->flat);
			CALL(self->device, PSSetShaderResources, 0, 1, &view);
			CALL(self->device, Draw, to - from, start + from);
		}
		first += fitting;
	}
	return S_OK;
#undef PIECE
}

static HRESULT WINAPI sprite_flush(ID3DX10Sprite *iface)
{
	sprite *const self = (sprite *)iface;
	const UINT both = SPRITE_BACK_TO_FRONT | SPRITE_FRONT_TO_BACK;
	if (!self->begun)
		return E_FAIL;
	if (!self->count)
		return S_OK;
	/* Begin takes the two orders together; only what comes after refuses them. */
	if ((self->flags & both) == both)
		return E_FAIL;
	if (self->flags & (both | SPRITE_SORT_TEXTURE))
		qsort_s(self->pieces, self->count, sizeof *self->pieces, in_order, &self->flags);
	const HRESULT result = draw_pieces(self, (const BYTE *)&self->pieces->own, sizeof *self->pieces, self->count);
	forget_pieces(self);
	return result;
}

static HRESULT WINAPI sprite_draw_now(ID3DX10Sprite *iface, sprite_piece *pieces, UINT count, UINT size, UINT flags)
{
	(void)flags;
	if (!pieces)
		return E_FAIL;
	return draw_pieces((sprite *)iface, (const BYTE *)pieces, size > sizeof *pieces ? size : sizeof *pieces, count);
}

static HRESULT WINAPI sprite_end(ID3DX10Sprite *iface)
{
	sprite *const self = (sprite *)iface;
	const HRESULT result = sprite_flush(iface);
	if (FAILED(result))
		return result;
	if (self->flags & SPRITE_SAVE_STATE)
		put_back_state(self->device, &self->before);
	self->begun = FALSE;
	return S_OK;
}

#define MATRIX(name, member) \
	static HRESULT WINAPI sprite_get_##name(ID3DX10Sprite *iface, D3DXMATRIX *out) \
	{ \
		if (!out) \
			return E_FAIL; \
		*out = ((sprite *)iface)->member; \
		return S_OK; \
	} \
	static HRESULT WINAPI sprite_set_##name(ID3DX10Sprite *iface, D3DXMATRIX *matrix) \
	{ \
		if (!matrix) \
			return E_FAIL; \
		((sprite *)iface)->member = *matrix; \
		return S_OK; \
	}
MATRIX(view, view)
MATRIX(projection, projection)

static HRESULT WINAPI sprite_get_device(ID3DX10Sprite *iface, ID3D10Device **out)
{
	if (!out)
		return E_FAIL;
	*out = ((sprite *)iface)->device;
	CALL(*out, AddRef);
	return S_OK;
}

static const ID3DX10SpriteVtbl sprite_methods = {sprite_query, sprite_add, sprite_release, sprite_begin, sprite_draw, sprite_flush, sprite_draw_now, sprite_end,
	sprite_get_view, sprite_set_view, sprite_get_projection, sprite_set_projection, sprite_get_device};

static HRESULT make_objects(sprite *self)
{
	static const D3D10_INPUT_ELEMENT_DESC elements[] = {
		{"A", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D10_INPUT_PER_VERTEX_DATA, 0}, {"B", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D10_INPUT_PER_VERTEX_DATA, 0},
		{"C", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D10_INPUT_PER_VERTEX_DATA, 0}, {"D", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 48, D3D10_INPUT_PER_VERTEX_DATA, 0},
		{"E", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 64, D3D10_INPUT_PER_VERTEX_DATA, 0}, {"F", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 80, D3D10_INPUT_PER_VERTEX_DATA, 0},
		{"G", 0, DXGI_FORMAT_R32_UINT, 0, 96, D3D10_INPUT_PER_VERTEX_DATA, 0}};
	const D3D10_BUFFER_DESC input = {self->capacity * sizeof(vertex), D3D10_USAGE_DYNAMIC, D3D10_BIND_VERTEX_BUFFER, D3D10_CPU_ACCESS_WRITE, 0},
		constants = {sizeof(D3DXMATRIX), D3D10_USAGE_DYNAMIC, D3D10_BIND_CONSTANT_BUFFER, D3D10_CPU_ACCESS_WRITE, 0};
	const D3D10_SAMPLER_DESC sampler = {.Filter = D3D10_FILTER_MIN_MAG_MIP_LINEAR, .AddressU = D3D10_TEXTURE_ADDRESS_CLAMP, .AddressV = D3D10_TEXTURE_ADDRESS_CLAMP,
		.AddressW = D3D10_TEXTURE_ADDRESS_CLAMP, .ComparisonFunc = D3D10_COMPARISON_NEVER, .MaxLOD = D3D10_FLOAT32_MAX};
#define CODE(index) codes[index]->lpVtbl->GetBufferPointer(codes[index]), codes[index]->lpVtbl->GetBufferSize(codes[index])
	HRESULT result = CALL(self->device, CreateVertexShader, CODE(0), &self->vertex);
	if (SUCCEEDED(result))
		result = CALL(self->device, CreateInputLayout, elements, COUNT(elements), CODE(0), &self->layout);
	if (SUCCEEDED(result))
		result = CALL(self->device, CreateGeometryShader, CODE(1), &self->geometry);
	if (SUCCEEDED(result))
		result = CALL(self->device, CreatePixelShader, CODE(2), &self->flat);
	if (SUCCEEDED(result))
		result = CALL(self->device, CreatePixelShader, CODE(3), &self->layered);
	if (SUCCEEDED(result))
		result = CALL(self->device, CreateSamplerState, &sampler, &self->sampler);
	if (SUCCEEDED(result))
		result = CALL(self->device, CreateBuffer, &constants, NULL, &self->constants);
	if (SUCCEEDED(result))
		result = CALL(self->device, CreateBuffer, &input, NULL, &self->input);
	return result;
#undef CODE
}

HRESULT WINAPI D3DX10CreateSprite(ID3D10Device *device, UINT size, ID3DX10Sprite **out)
{
	if (!device || !out)
		return D3DERR_INVALIDCALL;
	if (!InitOnceExecuteOnce(&compiled, compile_shaders, NULL, NULL))
		return E_FAIL;
	sprite *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->ID3DX10Sprite_iface.lpVtbl = &sprite_methods;
	self->references = 1;
	self->device = device;
	CALL(device, AddRef);
	self->capacity = MIN(size ? size : USUAL_PIECES, MOST_PIECES);
	D3DXMatrixIdentity(&self->view);
	D3DXMatrixIdentity(&self->projection);
	const HRESULT result = make_objects(self);
	if (FAILED(result)) {
		sprite_free(self);
		return result;
	}
	*out = &self->ID3DX10Sprite_iface;
	return S_OK;
}
#endif
