/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Devices of Direct3D 10: the newest the card can do, and one left with nothing of a program's on it. */
#include "helper.h"

#if DIRECT3D == 10
#include "drawing.h"

typedef HRESULT (WINAPI *create_function)(IDXGIAdapter *, D3D10_DRIVER_TYPE, HMODULE, UINT, D3D10_FEATURE_LEVEL1, UINT, DXGI_SWAP_CHAIN_DESC *, IDXGISwapChain **,
	ID3D10Device1 **);

HRESULT WINAPI D3DX10CreateDeviceAndSwapChain(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE type, HMODULE software, UINT flags, DXGI_SWAP_CHAIN_DESC *desc,
	IDXGISwapChain **chain, ID3D10Device **out)
{
	/* The library of the newer devices is only needed by programs that ask for one here. */
	const HMODULE library = LoadLibraryW(L"d3d10_1.dll");
	const create_function create = library ? (create_function)(void *)GetProcAddress(library, "D3D10CreateDeviceAndSwapChain1") : NULL;
	static const D3D10_FEATURE_LEVEL1 levels[] = {D3D10_FEATURE_LEVEL_10_1, D3D10_FEATURE_LEVEL_10_0};
	HRESULT result = E_FAIL;
	for (size_t index = 0; create && FAILED(result) && index < COUNT(levels); ++index)
		result = create(adapter, type, software, flags, levels[index], D3D10_1_SDK_VERSION, desc, chain, (ID3D10Device1 **)out);
	return result;
}

HRESULT WINAPI D3DX10CreateDevice(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE type, HMODULE software, UINT flags, ID3D10Device **out)
{
	return D3DX10CreateDeviceAndSwapChain(adapter, type, software, flags, NULL, NULL, out);
}

HRESULT WINAPI D3DX10GetFeatureLevel1(ID3D10Device *device, ID3D10Device1 **out)
{
	return device ? CALL(device, QueryInterface, &IID_ID3D10Device1, (void **)out) : E_INVALIDARG;
}

/* Everything that holds an object is emptied; the kind of shapes that are drawn is no object and stays. */
HRESULT WINAPI D3DX10UnsetAllDeviceObjects(ID3D10Device *device)
{
	static void *const nothing[D3D10_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT];
	static const UINT zeros[D3D10_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT];
	static const float factor[4];
	if (!device)
		return E_INVALIDARG;
	ID3D10Buffer *const *const buffers = (ID3D10Buffer *const *)nothing;
	ID3D10SamplerState *const *const samplers = (ID3D10SamplerState *const *)nothing;
	ID3D10ShaderResourceView *const *const views = (ID3D10ShaderResourceView *const *)nothing;
	enum { BUFFERS = D3D10_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT, SAMPLERS = D3D10_COMMONSHADER_SAMPLER_SLOT_COUNT, VIEWS = COUNT(nothing) };
#define EMPTY_STAGE(stage) \
	CALL(device, stage##SetShader, NULL); \
	CALL(device, stage##SetConstantBuffers, 0, BUFFERS, buffers); \
	CALL(device, stage##SetSamplers, 0, SAMPLERS, samplers); \
	CALL(device, stage##SetShaderResources, 0, VIEWS, views);
	EMPTY_STAGE(VS)
	EMPTY_STAGE(GS)
	EMPTY_STAGE(PS)
#undef EMPTY_STAGE
	CALL(device, IASetInputLayout, NULL);
	CALL(device, IASetVertexBuffers, 0, COUNT(zeros), buffers, zeros, zeros);
	CALL(device, IASetIndexBuffer, NULL, DXGI_FORMAT_R32_UINT, 0);
	CALL(device, SOSetTargets, 0, NULL, NULL);
	CALL(device, OMSetRenderTargets, 0, NULL, NULL);
	CALL(device, OMSetBlendState, NULL, factor, 0);
	CALL(device, OMSetDepthStencilState, NULL, 0);
	CALL(device, RSSetState, NULL);
	CALL(device, SetPredication, NULL, FALSE);
	return S_OK;
}
#endif
