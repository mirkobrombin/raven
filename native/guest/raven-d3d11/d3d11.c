/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Direct3D 11 component: d3d11.dll in front of the device library Raven is given (the DXVK build in RAVEN_D3D_DIRECTORY), which
 * it loads as d3d11-backend.dll. Each export hands the call to that library. */
#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>

static FARPROC backend(const char *name)
{
	static HMODULE module;
	if (!module)
		module = LoadLibraryW(L"d3d11-backend.dll");
	return module ? GetProcAddress(module, name) : NULL;
}

typedef HRESULT (WINAPI *create_device)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *, UINT, UINT,
	ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
typedef HRESULT (WINAPI *create_device_swap_chain)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *, UINT, UINT,
	const DXGI_SWAP_CHAIN_DESC *, IDXGISwapChain **, ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
typedef HRESULT (WINAPI *create_core_device)(IDXGIFactory *, IDXGIAdapter *, UINT, const D3D_FEATURE_LEVEL *, UINT, ID3D11Device **);
typedef HRESULT (WINAPI *create_on12)(IUnknown *, UINT, const D3D_FEATURE_LEVEL *, UINT, IUnknown *const *, UINT, UINT,
	ID3D11Device **, ID3D11DeviceContext **, D3D_FEATURE_LEVEL *);

__declspec(dllexport) HRESULT WINAPI D3D11CreateDevice(IDXGIAdapter *adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags,
	const D3D_FEATURE_LEVEL *levels, UINT count, UINT version, ID3D11Device **device, D3D_FEATURE_LEVEL *level, ID3D11DeviceContext **context)
{
	const create_device create = (create_device)(void *)backend("D3D11CreateDevice");
	if (!create)
		return E_FAIL;
	return create(adapter, type, software, flags, levels, count, version, device, level, context);
}

__declspec(dllexport) HRESULT WINAPI D3D11CreateDeviceAndSwapChain(IDXGIAdapter *adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags,
	const D3D_FEATURE_LEVEL *levels, UINT count, UINT version, const DXGI_SWAP_CHAIN_DESC *description, IDXGISwapChain **chain,
	ID3D11Device **device, D3D_FEATURE_LEVEL *level, ID3D11DeviceContext **context)
{
	const create_device_swap_chain create = (create_device_swap_chain)(void *)backend("D3D11CreateDeviceAndSwapChain");
	if (!create)
		return E_FAIL;
	return create(adapter, type, software, flags, levels, count, version, description, chain, device, level, context);
}

__declspec(dllexport) HRESULT WINAPI D3D11CoreCreateDevice(IDXGIFactory *factory, IDXGIAdapter *adapter, UINT flags,
	const D3D_FEATURE_LEVEL *levels, UINT count, ID3D11Device **device)
{
	const create_core_device create = (create_core_device)(void *)backend("D3D11CoreCreateDevice");
	if (!create)
		return E_FAIL;
	return create(factory, adapter, flags, levels, count, device);
}

__declspec(dllexport) HRESULT WINAPI D3D11On12CreateDevice(IUnknown *d3d12, UINT flags, const D3D_FEATURE_LEVEL *levels, UINT count,
	IUnknown *const *queues, UINT queue_count, UINT node, ID3D11Device **device, ID3D11DeviceContext **context, D3D_FEATURE_LEVEL *level)
{
	const create_on12 create = (create_on12)(void *)backend("D3D11On12CreateDevice");
	if (!create)
		return E_FAIL;
	return create(d3d12, flags, levels, count, queues, queue_count, node, device, context, level);
}
