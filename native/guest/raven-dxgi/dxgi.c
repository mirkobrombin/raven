/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven DXGI component: dxgi.dll in front of the dxgi.dll Raven is given (the DXVK build in RAVEN_D3D_DIRECTORY), which it loads as
 * dxgi-backend.dll. The factories come from that library, and every other name goes to it through dxgi.def. */
#define COBJMACROS
#include <windows.h>
#include <dxgi1_6.h>

static FARPROC backend(const char *name)
{
	static HMODULE module;
	if (!module)
		module = LoadLibraryW(L"dxgi-backend.dll");
	return module ? GetProcAddress(module, name) : NULL;
}

typedef HRESULT (WINAPI *create_factory)(REFIID, void **);
typedef HRESULT (WINAPI *create_factory2)(UINT, REFIID, void **);

__declspec(dllexport) HRESULT WINAPI CreateDXGIFactory(REFIID iid, void **factory)
{
	const create_factory create = (create_factory)(void *)backend("CreateDXGIFactory");
	if (!create)
		return E_FAIL;
	return create(iid, factory);
}

__declspec(dllexport) HRESULT WINAPI CreateDXGIFactory1(REFIID iid, void **factory)
{
	const create_factory create = (create_factory)(void *)backend("CreateDXGIFactory1");
	if (!create)
		return E_FAIL;
	return create(iid, factory);
}

__declspec(dllexport) HRESULT WINAPI CreateDXGIFactory2(UINT flags, REFIID iid, void **factory)
{
	const create_factory2 create = (create_factory2)(void *)backend("CreateDXGIFactory2");
	if (!create)
		return E_FAIL;
	return create(flags, iid, factory);
}
