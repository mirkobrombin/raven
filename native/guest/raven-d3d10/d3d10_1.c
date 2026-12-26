/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* d3d10_1.dll, the library through which programs create a Direct3D 10.1 device; everything else of it is what d3d10.dll does. */
#include "device.h"

static const IID device1_iid = {0x9b7e4c8f, 0x342c, 0x4106, {0xa1, 0x9f, 0x4f, 0x27, 0x04, 0xf6, 0x89, 0xf0}};

HRESULT WINAPI D3D10CreateDevice1(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE type, HMODULE software, UINT flags, D3D10_FEATURE_LEVEL1 level, UINT version,
	ID3D10Device1 **out)
{
	(void)version;
	return device_create(adapter, type, software, flags, level, &device1_iid, (void **)out);
}

HRESULT WINAPI D3D10CreateDeviceAndSwapChain1(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE type, HMODULE software, UINT flags, D3D10_FEATURE_LEVEL1 level, UINT version,
	DXGI_SWAP_CHAIN_DESC *desc, IDXGISwapChain **chain, ID3D10Device1 **out)
{
	ID3D10Device1 *device = NULL;
	if (chain)
		*chain = NULL;
	if (out)
		*out = NULL;
	HRESULT result = D3D10CreateDevice1(adapter, type, software, flags, level, version, &device);
	if (SUCCEEDED(result) && chain && desc)
		result = device_swap_chain((ID3D10Device *)device, desc, chain);
	if (SUCCEEDED(result) && out)
		*out = device;
	else if (device)
		ID3D10Device1_Release(device);
	return result;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
