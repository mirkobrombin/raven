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
