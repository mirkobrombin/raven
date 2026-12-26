/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Devices. One comes from the d3d10core.dll Raven is given (the DXVK build in RAVEN_D3D_DIRECTORY), whose D3D10CoreCreateDevice makes a device
 * for a DXGI adapter. The adapter is picked as Windows does for a null one, the first of a new factory. Only hardware devices exist: there is
 * no reference rasterizer behind them, and a request for WARP, the software rasterizer programs fall back to when told to avoid the GPU, is
 * served by the hardware device. */
#include "device.h"

typedef HRESULT (WINAPI *core_create_device)(IDXGIFactory *, IDXGIAdapter *, UINT, D3D_FEATURE_LEVEL, ID3D10Device **);
typedef HRESULT (WINAPI *create_factory)(REFIID, void **);

static const IID factory_iid = {0x7b7166ec, 0x21c7, 0x44ae, {0xb2, 0x1a, 0xc9, 0xae, 0x32, 0x1a, 0xe3, 0x69}};

static const IID dxgi_device_iid = {0x54ec77fa, 0x1377, 0x44e6, {0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c}};

static FARPROC function(const char *library, const char *name)
{
	HMODULE module = LoadLibraryA(library);
	return module ? GetProcAddress(module, name) : NULL;
}

HRESULT device_create(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE type, HMODULE software, UINT flags, D3D10_FEATURE_LEVEL1 level, REFIID iid,
	void **result)
{
	core_create_device create = (core_create_device)(void *)function("d3d10core.dll", "D3D10CoreCreateDevice");
	create_factory make_factory = (create_factory)(void *)function("dxgi.dll", "CreateDXGIFactory");
	IDXGIFactory *factory = NULL;
	IDXGIAdapter *chosen = adapter;
	ID3D10Device *device = NULL;
	HRESULT status;
	if (result)
		*result = NULL;
	if (type != D3D10_DRIVER_TYPE_HARDWARE && type != D3D10_DRIVER_TYPE_WARP)
		return DXGI_ERROR_UNSUPPORTED;
	if (!create || !make_factory)
		return DXGI_ERROR_UNSUPPORTED;
	if (adapter)
		status = IDXGIAdapter_GetParent(adapter, &factory_iid, (void **)&factory);
	else {
		status = make_factory(&factory_iid, (void **)&factory);
		if (SUCCEEDED(status))
			status = IDXGIFactory_EnumAdapters(factory, 0, &chosen);
	}
	if (SUCCEEDED(status))
		status = create(factory, chosen, flags, (D3D_FEATURE_LEVEL)level, &device);
	if (chosen && chosen != adapter)
		IDXGIAdapter_Release(chosen);
	if (factory)
		IDXGIFactory_Release(factory);
	if (FAILED(status))
		return status;
	/* Without a place for the device the call only asks whether one can be made. */
	if (!result) {
		ID3D10Device_Release(device);
		return S_FALSE;
	}
	status = ID3D10Device_QueryInterface(device, iid, result);
	ID3D10Device_Release(device);
	return status;
}

/* The swap chain comes from the factory of the device's own adapter. */
HRESULT device_swap_chain(ID3D10Device *device, DXGI_SWAP_CHAIN_DESC *desc, IDXGISwapChain **out)
{
	DXGI_SWAP_CHAIN_DESC own = *desc;
	IDXGIDevice *dxgi = NULL;
	IDXGIAdapter *adapter = NULL;
	IDXGIFactory *factory = NULL;
	HRESULT result = ID3D10Device_QueryInterface(device, &dxgi_device_iid, (void **)&dxgi);
	if (SUCCEEDED(result))
		result = IDXGIDevice_GetAdapter(dxgi, &adapter);
	if (SUCCEEDED(result))
		result = IDXGIAdapter_GetParent(adapter, &factory_iid, (void **)&factory);
	if (SUCCEEDED(result))
		result = IDXGIFactory_CreateSwapChain(factory, (IUnknown *)device, &own, out);
	if (factory)
		IDXGIFactory_Release(factory);
	if (adapter)
		IDXGIAdapter_Release(adapter);
	if (dxgi)
		IDXGIDevice_Release(dxgi);
	return result;
}
