/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Direct3D 11 component: d3d11.dll in front of the device library Raven is given (the DXVK build in RAVEN_D3D_DIRECTORY), which
 * it loads as d3d11-backend.dll. Each export hands the call to that library. On the way back the device also answers the interface of its
 * partner: the library's devices share one QueryInterface, which every interface of a device reaches, and that entry of its table is
 * replaced by one that serves the partner first. */
#include "partner.h"

typedef HRESULT (STDMETHODCALLTYPE *query_function)(IUnknown *, REFIID, void **);

static const IID dxgi_device_iid = {0x54ec77fa, 0x1377, 0x44e6, {0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c}};
static const IID device_iid = {0xdb6f6ddb, 0xac77, 0x4e88, {0x82, 0x53, 0x81, 0x9d, 0xf9, 0xbb, 0xf1, 0x40}};

/* The tables whose QueryInterface entry was replaced, each with the entry it had. Written under the lock before the entry changes. */
static struct {
	void **table;
	query_function query;
} replaced[4];
static SRWLOCK replacing = SRWLOCK_INIT;

static FARPROC backend(const char *name)
{
	static HMODULE module;
	if (!module)
		module = LoadLibraryW(L"d3d11-backend.dll");
	return module ? GetProcAddress(module, name) : NULL;
}

static HRESULT STDMETHODCALLTYPE device_query(IUnknown *device, REFIID iid, void **object)
{
	void **table = *(void ***)device;
	query_function query = NULL;
	for (int index = 0; index < ARRAYSIZE(replaced) && !query; ++index)
		if (replaced[index].table == table)
			query = replaced[index].query;
	if (!object || !is_partner(iid))
		return query(device, iid, object);
	*object = NULL;
	ID3D11Device *held = NULL;
	const HRESULT result = query(device, &device_iid, (void **)&held);
	return FAILED(result) ? result : make_partner(held, object);
}

/* Lets the devices of the library answer the partner's interface, once for each table of them. */
static void answer_partner(void *any)
{
	IUnknown *device = NULL;
	if (!any || FAILED(IUnknown_QueryInterface((IUnknown *)any, &dxgi_device_iid, (void **)&device)))
		return;
	void **table = *(void ***)device;
	AcquireSRWLockExclusive(&replacing);
	DWORD protection;
	for (int index = 0; table[0] != (void *)device_query && index < ARRAYSIZE(replaced); ++index)
		if (!replaced[index].table && VirtualProtect(table, sizeof(void *), PAGE_READWRITE, &protection)) {
			replaced[index].query = (query_function)table[0];
			replaced[index].table = table;
			MemoryBarrier();
			table[0] = (void *)device_query;
			VirtualProtect(table, sizeof(void *), protection, &protection);
		}
	ReleaseSRWLockExclusive(&replacing);
	IUnknown_Release(device);
}

typedef HRESULT (WINAPI *create_device)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *, UINT, UINT,
	ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
typedef HRESULT (WINAPI *create_device_swap_chain)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *, UINT, UINT,
	const DXGI_SWAP_CHAIN_DESC *, IDXGISwapChain **, ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
typedef HRESULT (WINAPI *create_core_device)(IDXGIFactory *, IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *, UINT, UINT,
	ID3D11Device **, D3D_FEATURE_LEVEL *);
typedef HRESULT (WINAPI *create_on12)(IUnknown *, UINT, const D3D_FEATURE_LEVEL *, UINT, IUnknown *const *, UINT, UINT,
	ID3D11Device **, ID3D11DeviceContext **, D3D_FEATURE_LEVEL *);

__declspec(dllexport) HRESULT WINAPI D3D11CreateDevice(IDXGIAdapter *adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags,
	const D3D_FEATURE_LEVEL *levels, UINT count, UINT version, ID3D11Device **device, D3D_FEATURE_LEVEL *level, ID3D11DeviceContext **context)
{
	const create_device create = (create_device)(void *)backend("D3D11CreateDevice");
	if (!create)
		return E_FAIL;
	const HRESULT result = create(adapter, type, software, flags, levels, count, version, device, level, context);
	if (SUCCEEDED(result) && device)
		answer_partner(*device);
	return result;
}

__declspec(dllexport) HRESULT WINAPI D3D11CreateDeviceAndSwapChain(IDXGIAdapter *adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags,
	const D3D_FEATURE_LEVEL *levels, UINT count, UINT version, const DXGI_SWAP_CHAIN_DESC *description, IDXGISwapChain **chain,
	ID3D11Device **device, D3D_FEATURE_LEVEL *level, ID3D11DeviceContext **context)
{
	const create_device_swap_chain create = (create_device_swap_chain)(void *)backend("D3D11CreateDeviceAndSwapChain");
	if (!create)
		return E_FAIL;
	const HRESULT result = create(adapter, type, software, flags, levels, count, version, description, chain, device, level, context);
	if (SUCCEEDED(result) && device)
		answer_partner(*device);
	return result;
}

__declspec(dllexport) HRESULT WINAPI D3D11CoreCreateDevice(IDXGIFactory *factory, IDXGIAdapter *adapter, D3D_DRIVER_TYPE type,
	HMODULE software, UINT flags, const D3D_FEATURE_LEVEL *levels, UINT count, UINT version, ID3D11Device **device, D3D_FEATURE_LEVEL *level)
{
	const create_core_device create = (create_core_device)(void *)backend("D3D11CoreCreateDevice");
	if (!create)
		return E_FAIL;
	const HRESULT result = create(factory, adapter, type, software, flags, levels, count, version, device, level);
	if (SUCCEEDED(result) && device)
		answer_partner(*device);
	return result;
}

__declspec(dllexport) HRESULT WINAPI D3D11On12CreateDevice(IUnknown *d3d12, UINT flags, const D3D_FEATURE_LEVEL *levels, UINT count,
	IUnknown *const *queues, UINT queue_count, UINT node, ID3D11Device **device, ID3D11DeviceContext **context, D3D_FEATURE_LEVEL *level)
{
	const create_on12 create = (create_on12)(void *)backend("D3D11On12CreateDevice");
	if (!create)
		return E_FAIL;
	const HRESULT result = create(d3d12, flags, levels, count, queues, queue_count, node, device, context, level);
	if (SUCCEEDED(result) && device)
		answer_partner(*device);
	return result;
}
