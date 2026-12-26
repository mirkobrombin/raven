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
