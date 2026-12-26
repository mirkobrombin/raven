/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The sprites and effects of Direct3D 10's helper library: what they draw, what they leave set on the device, and what they refuse. */
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include "../../native/guest/raven-d3dx11/drawing.h"
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "d3dx10_drawing_answers.inc"
#define KIND D3D10_DRIVER_TYPE_HARDWARE
#else
/* Windows without a card draws by the processor. */
#define KIND D3D10_DRIVER_TYPE_WARP
#endif

#define CALL(object, method, ...) (object)->lpVtbl->method(object, ##__VA_ARGS__)

enum { SIDE = 8 };

static ID3D10Device *device;
static ID3D10Texture2D *canvas, *copy;
static ID3D10RenderTargetView *target;
static ID3D10ShaderResourceView *plain, *other, *layers;

static int thousandths(float value) { return (int)(value * 1000 + (value < 0 ? -0.5f : 0.5f)); }

static ULONG references(void *object)
{
	IUnknown *const own = object;
	CALL(own, AddRef);
	return CALL(own, Release);
}

/* ---- the canvas ---- */

static ID3D10ShaderResourceView *view_of(const DWORD *colors, UINT side, UINT count)
{
	const D3D10_TEXTURE2D_DESC desc = {side, side, 1, count, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D10_USAGE_DEFAULT, D3D10_BIND_SHADER_RESOURCE, 0, 0};
	D3D10_SUBRESOURCE_DATA data[4];
	ID3D10Texture2D *texture = NULL;
	ID3D10ShaderResourceView *view = NULL;
	for (UINT index = 0; index < count; ++index)
		data[index] = (D3D10_SUBRESOURCE_DATA){colors + index * side * side, side * 4, 0};
	CALL(device, CreateTexture2D, &desc, data, &texture);
	CALL(device, CreateShaderResourceView, (ID3D10Resource *)texture, NULL, &view);
	CALL(texture, Release);
	return view;
}

static void prepare(void)
{
	static const DWORD four[] = {0xff0000ff, 0xff00ff00, 0xffff0000, 0x80ffffff}, one[] = {0xff808080, 0xff808080, 0xff808080, 0xff808080};
	static const DWORD three[] = {0xff000011, 0xff000011, 0xff000011, 0xff000011, 0xff002200, 0xff002200, 0xff002200, 0xff002200, 0xff330000, 0xff330000, 0xff330000, 0xff330000};
	D3D10_TEXTURE2D_DESC desc = {SIDE, SIDE, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D10_USAGE_DEFAULT, D3D10_BIND_RENDER_TARGET, 0, 0};
	CALL(device, CreateTexture2D, &desc, NULL, &canvas);
	desc.Usage = D3D10_USAGE_STAGING;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = D3D10_CPU_ACCESS_READ;
	CALL(device, CreateTexture2D, &desc, NULL, &copy);
	CALL(device, CreateRenderTargetView, (ID3D10Resource *)canvas, NULL, &target);
	plain = view_of(four, 2, 1);
	other = view_of(one, 2, 1);
	layers = view_of(three, 2, 3);
}

static void start(void)
{
	static const float white[] = {1, 1, 1, 1};
	const D3D10_VIEWPORT port = {0, 0, SIDE, SIDE, 0, 1};
	CALL(device, ClearState);
	CALL(device, OMSetRenderTargets, 1, &target, NULL);
	CALL(device, RSSetViewports, 1, &port);
	CALL(device, ClearRenderTargetView, target, white);
}

static void show_canvas(const char *what)
{
	D3D10_MAPPED_TEXTURE2D mapped;
	CALL(device, CopyResource, (ID3D10Resource *)copy, (ID3D10Resource *)canvas);
	note("%s:", what);
	if (FAILED(CALL(copy, Map, 0, D3D10_MAP_READ, 0, &mapped))) {
		note(" unreadable\n");
		return;
	}
	for (UINT y = 0; y < SIDE; ++y) {
		note(" |");
		for (UINT x = 0; x < SIDE; ++x) {
			const DWORD color = ((const DWORD *)((const BYTE *)mapped.pData + y * mapped.RowPitch))[x];
			if (color == 0xffffffff)
				note(" .");
			else
				note(" %x", color);
		}
	}
	note("\n");
	CALL(copy, Unmap, 0);
}

/* ---- the state of the device ---- */

static void show_state(const char *what)
{
	ID3D10BlendState *blend = NULL;
	ID3D10DepthStencilState *depth = NULL;
	ID3D10RasterizerState *raster = NULL;
	ID3D10InputLayout *layout = NULL;
	ID3D10VertexShader *vertex = NULL;
	ID3D10GeometryShader *geometry = NULL;
	ID3D10PixelShader *pixel = NULL;
	ID3D10SamplerState *sampler = NULL;
	ID3D10ShaderResourceView *view = NULL;
	ID3D10Buffer *buffers[4] = {NULL}, *input = NULL, *indices = NULL;
	D3D10_PRIMITIVE_TOPOLOGY topology;
	DXGI_FORMAT format;
	float factor[4];
	UINT mask, reference, stride, offset, index_offset;
	CALL(device, OMGetBlendState, &blend, factor, &mask);
	CALL(device, OMGetDepthStencilState, &depth, &reference);
	CALL(device, RSGetState, &raster);
	CALL(device, IAGetInputLayout, &layout);
	CALL(device, IAGetPrimitiveTopology, &topology);
	CALL(device, IAGetVertexBuffers, 0, 1, &input, &stride, &offset);
	CALL(device, IAGetIndexBuffer, &indices, &format, &index_offset);
	CALL(device, VSGetShader, &vertex);
	CALL(device, GSGetShader, &geometry);
	CALL(device, PSGetShader, &pixel);
	CALL(device, PSGetSamplers, 0, 1, &sampler);
	CALL(device, PSGetShaderResources, 0, 1, &view);
	note("%s: blend %d", what, blend != NULL);
	if (blend) {
		D3D10_BLEND_DESC desc;
		CALL(blend, GetDesc, &desc);
		note(" (%d %d %d %d %d %d %d %d %d)", desc.BlendEnable[0], desc.SrcBlend, desc.DestBlend, desc.BlendOp, desc.SrcBlendAlpha, desc.DestBlendAlpha, desc.BlendOpAlpha,
			desc.RenderTargetWriteMask[0], desc.AlphaToCoverageEnable);
		CALL(blend, Release);
	}
	note(" %d", thousandths(factor[0]));
	note(" %d", thousandths(factor[1]));
	note(" %d", thousandths(factor[2]));
	note(" %d", thousandths(factor[3]));
	note(" %x", mask);
	note(" depth %d", depth != NULL);
	if (depth) {
		D3D10_DEPTH_STENCIL_DESC desc;
		CALL(depth, GetDesc, &desc);
		note(" (%d %d %d %d)", desc.DepthEnable, desc.DepthWriteMask, desc.DepthFunc, desc.StencilEnable);
		CALL(depth, Release);
	}
	note(" %d raster %d", reference, raster != NULL);
	if (raster) {
		D3D10_RASTERIZER_DESC desc;
		CALL(raster, GetDesc, &desc);
		note(" (%d %d %d)", desc.FillMode, desc.CullMode, desc.ScissorEnable);
		CALL(raster, Release);
	}
	note(" topology %d layout %d shaders %d %d %d sampler %d", topology, layout != NULL, vertex != NULL, geometry != NULL, pixel != NULL, sampler != NULL);
	if (sampler) {
		D3D10_SAMPLER_DESC desc;
		CALL(sampler, GetDesc, &desc);
		note(" (%x", desc.Filter);
		note(" %d", desc.AddressU);
		note(" %d", desc.AddressV);
		note(" %d", desc.AddressW);
		note(" %d", desc.MaxAnisotropy);
		note(" %d", thousandths(desc.MinLOD));
		note(" %d", desc.MaxLOD > 100);
		note(")");
		CALL(sampler, Release);
	}
	note(" view %d input %d indices %d", view == plain ? 1 : view == other ? 2 : view ? 3 : 0, input != NULL, indices != NULL);
	if (layout)
		CALL(layout, Release);
	if (vertex)
		CALL(vertex, Release);
	if (geometry)
		CALL(geometry, Release);
	if (pixel)
		CALL(pixel, Release);
	if (view)
		CALL(view, Release);
	if (input)
		CALL(input, Release);
	if (indices)
		CALL(indices, Release);
	for (int stage = 0; stage < 3; ++stage) {
		stage == 0 ? CALL(device, VSGetConstantBuffers, 0, 4, buffers) : stage == 1 ? CALL(device, GSGetConstantBuffers, 0, 4, buffers) :
			CALL(device, PSGetConstantBuffers, 0, 4, buffers);
		note(" ");
		for (int index = 0; index < 4; ++index) {
			note("%d", buffers[index] != NULL);
			if (buffers[index])
				CALL(buffers[index], Release);
			buffers[index] = NULL;
		}
	}
	note("\n");
}

/* A state of the program's own, all of it other than what a device starts with. */
static void set_own_state(void)
{
	static const float factor[] = {0.1f, 0.2f, 0.3f, 0.4f};
	const D3D10_BLEND_DESC blend_desc = {.BlendEnable = {TRUE}, .SrcBlend = D3D10_BLEND_SRC_ALPHA, .DestBlend = D3D10_BLEND_INV_SRC_ALPHA, .BlendOp = D3D10_BLEND_OP_ADD,
		.SrcBlendAlpha = D3D10_BLEND_ONE, .DestBlendAlpha = D3D10_BLEND_ZERO, .BlendOpAlpha = D3D10_BLEND_OP_ADD, .RenderTargetWriteMask = {15}};
	const D3D10_DEPTH_STENCIL_DESC depth_desc = {TRUE, D3D10_DEPTH_WRITE_MASK_ZERO, D3D10_COMPARISON_GREATER, FALSE, 255, 255,
		{D3D10_STENCIL_OP_KEEP, D3D10_STENCIL_OP_KEEP, D3D10_STENCIL_OP_KEEP, D3D10_COMPARISON_ALWAYS},
		{D3D10_STENCIL_OP_KEEP, D3D10_STENCIL_OP_KEEP, D3D10_STENCIL_OP_KEEP, D3D10_COMPARISON_ALWAYS}};
	const D3D10_RASTERIZER_DESC raster_desc = {.FillMode = D3D10_FILL_SOLID, .CullMode = D3D10_CULL_FRONT, .DepthClipEnable = TRUE};
	const D3D10_SAMPLER_DESC sampler_desc = {.Filter = D3D10_FILTER_MIN_MAG_MIP_POINT, .AddressU = D3D10_TEXTURE_ADDRESS_WRAP, .AddressV = D3D10_TEXTURE_ADDRESS_WRAP,
		.AddressW = D3D10_TEXTURE_ADDRESS_WRAP, .MaxAnisotropy = 1, .ComparisonFunc = D3D10_COMPARISON_NEVER, .MaxLOD = 5};
	/* A device doesn't hold what is set on it, so these stay. */
	static ID3D10BlendState *blend;
	static ID3D10DepthStencilState *depth;
	static ID3D10RasterizerState *raster;
	static ID3D10SamplerState *sampler;
	if (!blend) {
		CALL(device, CreateBlendState, &blend_desc, &blend);
		CALL(device, CreateDepthStencilState, &depth_desc, &depth);
		CALL(device, CreateRasterizerState, &raster_desc, &raster);
		CALL(device, CreateSamplerState, &sampler_desc, &sampler);
	}
	CALL(device, OMSetBlendState, blend, factor, 0x1234567);
	CALL(device, OMSetDepthStencilState, depth, 7);
	CALL(device, RSSetState, raster);
	CALL(device, PSSetSamplers, 0, 1, &sampler);
	CALL(device, PSSetShaderResources, 0, 1, &other);
	CALL(device, IASetPrimitiveTopology, D3D10_PRIMITIVE_TOPOLOGY_LINELIST);
}

/* ---- sprites ---- */

static sprite_piece piece_at(float x, float y, float width, float height, ID3D10ShaderResourceView *view)
{
	const sprite_piece out = {{{{width, 0, 0, 0, 0, height, 0, 0, 0, 0, 1, 0, x, y, 0, 1}}}, {0, 0}, {1, 1}, {1, 1, 1, 1}, view, 0};
	return out;
}

static void refusals(ID3DX10Sprite *sprite)
{
	D3DXMATRIX matrix;
	ID3D10Device *same = NULL;
	void *face = NULL;
	sprite_piece piece = piece_at(0, 0, 1, 1, plain);
	HRESULT result = CALL(sprite, GetDevice, NULL);
	note("device %x", result);
	result = CALL(sprite, GetDevice, &same);
	note(" %x %d\n", result, same == device);
	if (same)
		CALL(same, Release);
	result = CALL(sprite, QueryInterface, &IID_ID3DX10Sprite, &face);
	note("faces %x", result);
	if (SUCCEEDED(result))
		CALL(sprite, Release);
	result = CALL(sprite, QueryInterface, &IID_IUnknown, &face);
	note(" %x", result);
	if (SUCCEEDED(result))
		CALL(sprite, Release);
	result = CALL(sprite, QueryInterface, &IID_ID3DX10Font, &face);
	note(" %x %d\n", result, face != NULL);
	for (int which = 0; which < 2; ++which) {
		HRESULT (WINAPI *const get)(ID3DX10Sprite *, D3DXMATRIX *) = which ? sprite->lpVtbl->GetProjectionTransform : sprite->lpVtbl->GetViewTransform;
		HRESULT (WINAPI *const set)(ID3DX10Sprite *, D3DXMATRIX *) = which ? sprite->lpVtbl->SetProjectionTransform : sprite->lpVtbl->SetViewTransform;
		note("matrix %x", get(sprite, NULL));
		note(" %x", set(sprite, NULL));
		result = get(sprite, &matrix);
		note(" %x:", result);
		for (int index = 0; index < 16; ++index)
			note(" %d", thousandths(((float *)&matrix)[index]));
		note("\n");
	}
	static const UINT flags[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 16, 24, 31, 32, 64, 0x80000000, 0xffffffff};
	for (int index = 0; index < ARRAYSIZE(flags); ++index) {
		result = CALL(sprite, Begin, flags[index]);
		note("begin %x: %x", flags[index], result);
		result = CALL(sprite, Begin, 0);
		note(" again %x", result);
		result = CALL(sprite, Flush);
		note(" flush %x", result);
		result = CALL(sprite, End);
		note(" end %x", result);
		result = CALL(sprite, End);
		note(" again %x", result);
		result = CALL(sprite, Flush);
		note(" flush %x\n", result);
	}
	result = CALL(sprite, DrawSpritesBuffered, &piece, 1);
	note("outside %x", result);
	result = CALL(sprite, DrawSpritesImmediate, &piece, 1, 0, 0);
	note(" %x\n", result);
	result = CALL(sprite, Begin, 0);
	result = CALL(sprite, DrawSpritesBuffered, NULL, 0);
	note("draw none %x", result);
	result = CALL(sprite, DrawSpritesBuffered, &piece, 0);
	note(" %x", result);
	result = CALL(sprite, DrawSpritesBuffered, NULL, 1);
	note(" %x", result);
	result = CALL(sprite, DrawSpritesImmediate, NULL, 0, 0, 0);
	note(" at once %x", result);
	result = CALL(sprite, DrawSpritesImmediate, &piece, 0, 0, 0);
	note(" %x", result);
	result = CALL(sprite, DrawSpritesImmediate, NULL, 1, 0, 0);
	note(" %x", result);
	static const UINT sizes[] = {1, 64, sizeof(sprite_piece) - 4, sizeof(sprite_piece), sizeof(sprite_piece) + 4, 200};
	sprite_piece many[4] = {piece, piece, piece, piece};
	for (int index = 0; index < ARRAYSIZE(sizes); ++index) {
		result = CALL(sprite, DrawSpritesImmediate, many, 1, sizes[index], 0);
		note(" %x", result);
	}
	for (UINT flag = 1; flag < 64; flag *= 2) {
		result = CALL(sprite, DrawSpritesImmediate, many, 1, 0, flag);
		note(" flag %x", result);
	}
	result = CALL(sprite, End);
	note(" %x\n", result);
}

static void states(ID3DX10Sprite *sprite)
{
	static const UINT flags[] = {0, SPRITE_SAVE_STATE};
	sprite_piece piece = piece_at(0, 0, 1, 1, plain);
	for (int own = 0; own < 2; ++own)
		for (int index = 0; index < ARRAYSIZE(flags); ++index) {
			start();
			if (own)
				set_own_state();
			note("states %d %x\n", own, flags[index]);
			show_state("before");
			CALL(sprite, Begin, flags[index]);
			show_state("begun");
			CALL(sprite, DrawSpritesBuffered, &piece, 1);
			show_state("drawn");
			CALL(sprite, Flush);
			show_state("flushed");
			CALL(sprite, DrawSpritesImmediate, &piece, 1, 0, 0);
			show_state("at once");
			CALL(sprite, End);
			show_state("ended");
			show_canvas("canvas");
		}
	start();
	set_own_state();
	CALL(sprite, DrawSpritesImmediate, &piece, 1, 0, 0);
	show_state("outside");
	show_canvas("canvas");
	/* What the program sets after the start. */
	start();
	CALL(sprite, Begin, 0);
	set_own_state();
	CALL(sprite, DrawSpritesBuffered, &piece, 1);
	CALL(sprite, End);
	show_state("set within");
	show_canvas("canvas");
}

static D3DXMATRIX camera, lens;

static void draw_all(const char *what, UINT flags, sprite_piece *pieces, UINT count)
{
	ID3DX10Sprite *sprite = NULL;
	start();
	D3DX10CreateSprite(device, 0, &sprite);
	CALL(sprite, SetViewTransform, &camera);
	CALL(sprite, SetProjectionTransform, &lens);
	CALL(sprite, Begin, flags);
	HRESULT result = CALL(sprite, DrawSpritesBuffered, pieces, count);
	note("%s %x", what, result);
	result = CALL(sprite, End);
	note(" %x ", result);
	show_canvas("canvas");
	CALL(sprite, Release);
}

static void pictures(void)
{
	camera = lens = piece_at(0, 0, 1, 1, NULL).matWorld;
	sprite_piece pieces[4] = {piece_at(-0.5f, 0.5f, 1, 1, plain), piece_at(0.5f, 0.5f, 1, 1, other), piece_at(-0.5f, -0.5f, 1, 1, plain), piece_at(0.5f, -0.5f, 0.5f, 1, plain)};
	pieces[2].TexCoord = (D3DXVECTOR2){0.75f, 0.25f};
	pieces[2].TexSize = (D3DXVECTOR2){0, 0};
	pieces[3].TexCoord = (D3DXVECTOR2){0.25f, 0.25f};
	pieces[3].TexSize = (D3DXVECTOR2){0.5f, 0.5f};
	draw_all("four", 0, pieces, 4);
	draw_all("four by texture", SPRITE_SORT_TEXTURE, pieces, 4);
	pieces[0].ColorModulate = (D3DXCOLOR){0.5f, 1, 0, 1};
	pieces[1].ColorModulate = (D3DXCOLOR){1, 1, 1, 0.5f};
	pieces[2].ColorModulate = (D3DXCOLOR){2, 2, 2, 2};
	pieces[3].ColorModulate = (D3DXCOLOR){-1, 0, 1, 0};
	draw_all("colors", 0, pieces, 4);
	/* One over the other, by the order given or by depth. */
	static const UINT flags[] = {0, SPRITE_SORT_TEXTURE, SPRITE_BACK_TO_FRONT, SPRITE_FRONT_TO_BACK, SPRITE_BACK_TO_FRONT | SPRITE_FRONT_TO_BACK,
		SPRITE_BACK_TO_FRONT | SPRITE_SORT_TEXTURE, SPRITE_FRONT_TO_BACK | SPRITE_SORT_TEXTURE, SPRITE_ADDREF_TEXTURES};
	for (int index = 0; index < ARRAYSIZE(flags); ++index) {
		static const float depths[] = {0.5f, 0.2f, 0.8f, 0.5f};
		char name[32];
		wsprintfA(name, "sorted %x", flags[index]);
		for (int place = 0; place < 4; ++place) {
			pieces[place] = piece_at(0, 0, 1 - place * 0.0f, 1, other);
			pieces[place].matWorld.m[3][0] = -0.75f + place * 0.25f;
			pieces[place].matWorld.m[3][2] = depths[place];
			pieces[place].ColorModulate = (D3DXCOLOR){place == 0, place == 1, place == 2, 1};
		}
		draw_all(name, flags[index], pieces, 4);
	}
	/* Layers of an array, by their index and beyond it. */
	for (int place = 0; place < 4; ++place) {
		pieces[place] = piece_at(-0.75f + place * 0.5f, 0, 0.5f, 1, layers);
		pieces[place].TextureIndex = place;
	}
	draw_all("layers", 0, pieces, 4);
	pieces[0].pTexture = plain;
	pieces[0].TextureIndex = 5;
	pieces[1].pTexture = NULL;
	draw_all("of nothing", 0, pieces, 4);
	/* Seen through both matrices. */
	camera = piece_at(1, 0, 1, 1, NULL).matWorld;
	lens = piece_at(0, 0.25f, 0.5f, 0.5f, NULL).matWorld;
	pieces[0] = piece_at(0, 0, 1, 1, plain);
	draw_all("seen", 0, pieces, 1);
	pieces[0].matWorld.m[0][1] = 1;
	pieces[0].matWorld.m[1][1] = -1;
	draw_all("slanted", 0, pieces, 1);
	/* What the last value of a place does, and a color beyond the whole of it. */
	pieces[0].matWorld.m[3][3] = 2;
	draw_all("divided", 0, pieces, 1);
	lens.m[2][3] = 1;
	pieces[0].matWorld.m[3][2] = 1;
	draw_all("far", 0, pieces, 1);
	camera = lens = piece_at(0, 0, 1, 1, NULL).matWorld;
	for (int place = 0; place < 4; ++place) {
		pieces[place] = piece_at(-0.75f + place * 0.5f, 0, 0.5f, 2, other);
		pieces[place].ColorModulate = (D3DXCOLOR){place * 0.7f, 1.5f, -0.5f, 1.2f};
		pieces[place].matWorld.m[3][2] = place - 1.5f;
	}
	draw_all("bright and deep", 0, pieces, 4);
}

static void counts(void)
{
	static const UINT sizes[] = {0, 1, 3, 4096, 4097, 100000};
	static sprite_piece many[5000];
	for (int index = 0; index < ARRAYSIZE(many); ++index)
		many[index] = piece_at(-0.875f + index % 8 * 0.25f, -0.875f + index / 8 % 8 * 0.25f, 0.25f, 0.25f, index & 1 ? other : plain);
	for (int size = 0; size < ARRAYSIZE(sizes); ++size) {
		ID3DX10Sprite *sprite = NULL;
		const ULONG before = references(device);
		HRESULT result = D3DX10CreateSprite(device, sizes[size], &sprite);
		note("sprite of %d", sizes[size]);
		note(": %x", result);
		note(" %d", references(device) > before);
		note("\n");
		if (FAILED(result))
			continue;
		static const UINT all[] = {1, 3, 4, 64, 4096, 5000};
		for (int count = 0; count < ARRAYSIZE(all); ++count) {
			start();
			const ULONG held = references(plain);
			result = CALL(sprite, Begin, count & 1 ? SPRITE_ADDREF_TEXTURES : 0);
			result = CALL(sprite, DrawSpritesBuffered, many, all[count]);
			note("%d", all[count]);
			note(": buffered %x", result);
			note(" held %d", (int)(references(plain) - held));
			result = CALL(sprite, DrawSpritesBuffered, many, 1);
			note(" more %x", result);
			result = CALL(sprite, Flush);
			note(" flush %x", result);
			note(" held %d", (int)(references(plain) - held));
			result = CALL(sprite, DrawSpritesImmediate, many, all[count], 0, 0);
			note(" at once %x", result);
			result = CALL(sprite, End);
			note(" end %x\n", result);
		}
		show_canvas("canvas");
		CALL(sprite, Begin, SPRITE_ADDREF_TEXTURES);
		CALL(sprite, DrawSpritesBuffered, many, 1);
		note("left %d\n", CALL(sprite, Release));
	}
	note("device left as it was %d\n", references(plain));
}

/* ---- effects ---- */

static const char source[] =
	"float4 tint; Texture2D picture; SamplerState smooth { Filter = MIN_MAG_MIP_LINEAR; };\n"
	"float4 vs(float4 at : POSITION) : SV_Position { return at; }\n"
	"float4 ps(float4 at : SV_Position) : SV_Target { return tint * SCALE; }\n"
	"technique10 one { pass first { SetVertexShader(CompileShader(vs_4_0, vs())); SetGeometryShader(NULL); SetPixelShader(CompileShader(ps_4_0, ps())); } }\n";
static const char shared_source[] = "shared cbuffer common { float4 tint; };";
static const char wrong_source[] = "float4 tint = ; technique10 one { }";
static const D3D_SHADER_MACRO scale[] = {{"SCALE", "2"}, {NULL, NULL}};

#define UNTOUCHED ((void *)(ULONG_PTR)0x1234)

static void show_effect(const char *what, HRESULT result, ID3D10Effect *effect, ID3D10Blob *errors, HRESULT also)
{
	note("%s: %x %x effect %s errors %s", what, result, also, effect == UNTOUCHED ? "same" : effect ? "made" : "none", errors == UNTOUCHED ? "same" : errors ? "told" : "none");
	if (effect && effect != UNTOUCHED) {
		D3D10_EFFECT_DESC desc;
		CALL(effect, GetDesc, &desc);
		note(" valid %d", CALL(effect, IsValid));
		note(" child %d", desc.IsChildEffect);
		note(" buffers %d", desc.ConstantBuffers);
		note(" shared %d", desc.SharedConstantBuffers);
		note(" variables %d", desc.GlobalVariables);
		note(" techniques %d", desc.Techniques);
		note(" left %d", CALL(effect, Release));
	}
	if (errors && errors != UNTOUCHED)
		CALL(errors, Release);
	note("\n");
}

static void effects(void)
{
	static const char *const profiles[] = {NULL, "", "fx_4_0", "fx_4_1", "fx_2_0", "vs_4_0", "none"};
	ID3D10Effect *effect;
	ID3D10EffectPool *pool = NULL;
	ID3D10Blob *errors, *code = NULL;
	HRESULT also, result;
#define FRESH (effect = UNTOUCHED, errors = UNTOUCHED, also = 0x5555)
	for (int index = 0; index < ARRAYSIZE(profiles); ++index) {
		FRESH;
		result = D3DX10CreateEffectFromMemory(source, sizeof source - 1, "own", scale, NULL, profiles[index], 0, 0, device, NULL, NULL, &effect, &errors, &also);
		show_effect(profiles[index] ? profiles[index] : "no profile", result, effect, errors, also);
	}
	FRESH;
	result = D3DX10CreateEffectFromMemory(NULL, 0, NULL, NULL, NULL, "fx_4_0", 0, 0, device, NULL, NULL, &effect, &errors, &also);
	show_effect("no text", result, effect, errors, also);
	FRESH;
	result = D3DX10CreateEffectFromMemory(source, 0, NULL, scale, NULL, "fx_4_0", 0, 0, device, NULL, NULL, &effect, &errors, &also);
	show_effect("text of no size", result, effect, errors, also);
	FRESH;
	result = D3DX10CreateEffectFromMemory(source, sizeof source - 1, NULL, scale, NULL, "fx_4_0", 0, 0, NULL, NULL, NULL, &effect, &errors, &also);
	show_effect("no device", result, effect, errors, also);
	FRESH;
	result = D3DX10CreateEffectFromMemory(wrong_source, sizeof wrong_source - 1, NULL, NULL, NULL, "fx_4_0", 0, 0, device, NULL, NULL, &effect, &errors, &also);
	show_effect("wrong", result, effect, errors, also);
	FRESH;
	result = D3DX10CreateEffectFromMemory(wrong_source, sizeof wrong_source - 1, NULL, NULL, NULL, "fx_4_0", 0, 0, device, NULL, NULL, &effect, NULL, NULL);
	show_effect("wrong and untold", result, effect, errors, also);
	FRESH;
	result = D3DX10CreateEffectFromFileW(L"missing.fx", NULL, NULL, "fx_4_0", 0, 0, device, NULL, NULL, &effect, &errors, &also);
	show_effect("missing file", result, effect, errors, also);
	FRESH;
	result = D3DX10CreateEffectFromFileA("missing.fx", NULL, NULL, "fx_4_0", 0, 0, device, NULL, NULL, &effect, &errors, &also);
	show_effect("missing file", result, effect, errors, also);
	FRESH;
	result = D3DX10CreateEffectFromFileA(NULL, NULL, NULL, "fx_4_0", 0, 0, device, NULL, NULL, &effect, &errors, &also);
	show_effect("no file", result, effect, errors, also);
	FRESH;
	result = D3DX10CreateEffectFromResourceA(NULL, "missing", "own", NULL, NULL, "fx_4_0", 0, 0, device, NULL, NULL, &effect, &errors, &also);
	show_effect("missing resource", result, effect, errors, also);
	FRESH;
	result = D3DX10CreateEffectFromResourceW(NULL, L"missing", L"own", NULL, NULL, "fx_4_0", 0, 0, device, NULL, NULL, &effect, &errors, &also);
	show_effect("missing resource", result, effect, errors, also);

	DWORD done;
	const HANDLE file = CreateFileA("d3dx10-drawing.fx", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	WriteFile(file, source, sizeof source - 1, &done, NULL);
	CloseHandle(file);
	FRESH;
	result = D3DX10CreateEffectFromFileW(L"d3dx10-drawing.fx", scale, NULL, "fx_4_0", 0, 0, device, NULL, NULL, &effect, &errors, &also);
	show_effect("file", result, effect, errors, also);
	FRESH;
	result = D3DX10CreateEffectFromFileA("d3dx10-drawing.fx", scale, NULL, "fx_4_0", 0, 0, device, NULL, NULL, &effect, &errors, &also);
	show_effect("file", result, effect, errors, also);
	DeleteFileA("d3dx10-drawing.fx");

	/* Compiled text needs no profile. */
	result = D3DX10CompileFromMemory(source, sizeof source - 1, NULL, scale, NULL, NULL, "fx_4_0", 0, 0, NULL, &code, NULL, NULL);
	note("compiled %x\n", result);
	if (code) {
		FRESH;
		result = D3DX10CreateEffectFromMemory(CALL(code, GetBufferPointer), CALL(code, GetBufferSize), NULL, NULL, NULL, NULL, 0, 0, device, NULL, NULL, &effect, &errors, &also);
		show_effect("compiled", result, effect, errors, also);
		FRESH;
		result = D3DX10CreateEffectFromMemory(CALL(code, GetBufferPointer), 40, NULL, NULL, NULL, NULL, 0, 0, device, NULL, NULL, &effect, &errors, &also);
		show_effect("cut", result, effect, errors, also);
		CALL(code, Release);
	}

	/* A pool and a child of it. */
	errors = UNTOUCHED;
	also = 0x5555;
	result = D3DX10CreateEffectPoolFromMemory(shared_source, sizeof shared_source - 1, NULL, NULL, NULL, "fx_4_0", 0, 0, device, NULL, &pool, &errors, &also);
	note("pool %x %x %d errors %d\n", result, also, pool != NULL, errors == UNTOUCHED ? 2 : errors != NULL);
	static const char child[] = "shared cbuffer common { float4 tint; }; float4 own; technique10 one { pass first { } }";
	static const UINT flags[] = {0, D3D10_EFFECT_COMPILE_CHILD_EFFECT};
	for (int index = 0; index < 4; ++index) {
		FRESH;
		result = D3DX10CreateEffectFromMemory(child, sizeof child - 1, NULL, NULL, NULL, "fx_4_0", 0, flags[index & 1], device, index & 2 ? pool : NULL, NULL, &effect, &errors, &also);
		show_effect("child", result, effect, errors, also);
	}
	if (pool)
		note("pool left %d\n", CALL(pool, Release));
	pool = UNTOUCHED;
	result = D3DX10CreateEffectPoolFromMemory(wrong_source, sizeof wrong_source - 1, NULL, NULL, NULL, "fx_4_0", 0, 0, device, NULL, &pool, NULL, &also);
	note("wrong pool %x %x %d\n", result, also, pool == UNTOUCHED ? 2 : pool != NULL);
	pool = UNTOUCHED;
	result = D3DX10CreateEffectPoolFromFileA("missing.fx", NULL, NULL, "fx_4_0", 0, 0, device, NULL, &pool, NULL, &also);
	note("missing pool %x %x %d\n", result, also, pool == UNTOUCHED ? 2 : pool != NULL);

	/* The same as steps a program takes itself, and on the threads of a pump. */
	data_processor *processor = NULL;
	FRESH;
	result = D3DX10CreateAsyncEffectCreateProcessor("own", scale, NULL, "fx_4_0", 0, 0, device, NULL, &errors, &processor);
	note("processor %x", result);
	if (SUCCEEDED(result)) {
		result = CALL(processor, Process, (void *)source, sizeof source - 1);
		note(" %x", result);
		result = CALL(processor, CreateDeviceObject, (void **)&effect);
		note(" %x", result);
		result = CALL(processor, Destroy);
		show_effect(" by steps", result, effect, errors, also);
	}
	processor = NULL;
	result = D3DX10CreateAsyncEffectCreateProcessor("own", scale, NULL, "fx_4_0", 0, 0, NULL, NULL, NULL, &processor);
	note("processor without a device %x\n", result);
	if (SUCCEEDED(result))
		CALL(processor, Destroy);
	thread_pump *pump = NULL;
	result = D3DX10CreateThreadPump(1, 1, &pump);
	if (SUCCEEDED(result)) {
		FRESH;
		result = D3DX10CreateEffectFromMemory(source, sizeof source - 1, "own", scale, NULL, "fx_4_0", 0, 0, device, NULL, pump, &effect, &errors, &also);
		note("pumped %x", result);
		result = CALL(pump, WaitForAllItems);
		show_effect(" in the end", result, effect, errors, also);
		CALL(pump, Release);
	}
}

static void devices(void)
{
	ID3D10Device *own = NULL;
	ID3D10Device1 *newer = NULL;
	IDXGISwapChain *chain = NULL;
	HRESULT result = D3DX10CreateDevice(NULL, KIND, NULL, 0, &own);
	note("device %x %d", result, own != NULL);
	if (own) {
		result = D3DX10GetFeatureLevel1(own, &newer);
		note(" newer %x %d", result, newer != NULL);
		if (newer) {
			note(" level %x", CALL(newer, GetFeatureLevel));
			CALL(newer, Release);
		}
		result = D3DX10UnsetAllDeviceObjects(own);
		note(" unset %x", result);
		note(" left %d", CALL(own, Release));
	}
	result = D3DX10UnsetAllDeviceObjects(NULL);
	note(" unset none %x\n", result);
	const HWND window = CreateWindowExA(0, "STATIC", "chain", WS_OVERLAPPED, 0, 0, 64, 64, NULL, NULL, NULL, NULL);
	DXGI_SWAP_CHAIN_DESC desc = {.BufferDesc = {64, 64, {0, 0}, DXGI_FORMAT_R8G8B8A8_UNORM}, .SampleDesc = {1, 0}, .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = 1,
		.OutputWindow = window, .Windowed = TRUE};
	own = NULL;
	result = D3DX10CreateDeviceAndSwapChain(NULL, KIND, NULL, 0, &desc, &chain, &own);
	note("device and chain %x %d %d\n", result, chain != NULL, own != NULL);
	if (chain)
		CALL(chain, Release);
	if (own)
		CALL(own, Release);
	start();
	set_own_state();
	result = D3DX10UnsetAllDeviceObjects(device);
	note("unset %x ", result);
	show_state("state");
}

__declspec(dllexport) void raven_entry(void)
{
	HRESULT (WINAPI *const create)(IDXGIAdapter *, D3D10_DRIVER_TYPE, HMODULE, UINT, D3D10_FEATURE_LEVEL1, UINT, ID3D10Device1 **) =
		(void *)GetProcAddress(LoadLibraryA("d3d10_1.dll"), "D3D10CreateDevice1");
	HRESULT result = create(NULL, KIND, NULL, 0, D3D10_FEATURE_LEVEL_10_1, D3D10_1_SDK_VERSION, (ID3D10Device1 **)&device);
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	note("device %x\n", result);
	if (SUCCEEDED(result)) {
		ID3DX10Sprite *sprite = UNTOUCHED;
		prepare();
		result = D3DX10CreateSprite(NULL, 0, &sprite);
		note("no device %x %d", result, sprite == UNTOUCHED);
		result = D3DX10CreateSprite(device, 0, NULL);
		note(" nowhere %x", result);
		start();
		result = D3DX10CreateSprite(device, 0, &sprite);
		note(" made %x ", result);
		show_state("then");
		if (SUCCEEDED(result)) {
			refusals(sprite);
			states(sprite);
			pictures();
			note("sprite left %d\n", CALL(sprite, Release));
			counts();
		}
		effects();
		devices();
	}
	measured_end();
}
