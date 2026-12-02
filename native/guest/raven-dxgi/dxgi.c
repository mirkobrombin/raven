/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven DXGI component: dxgi.dll in front of the dxgi.dll Raven is given (the DXVK build in RAVEN_D3D_DIRECTORY), which it loads as
 * dxgi-backend.dll. The factories come from that library, and Raven looks at the table of their methods as they are made. Every other
 * name goes to the library through dxgi.def. */
#define COBJMACROS
#include <windows.h>
#include <dxgi1_6.h>

static const IID factory7_iid = {0xa4966eed, 0x76db, 0x44da, {0x84, 0xc1, 0xee, 0x9a, 0x7a, 0xfb, 0x20, 0xa8}};

/* The tables already looked at. */
static void **seen[4];
static SRWLOCK lock = SRWLOCK_INIT;

static FARPROC backend(const char *name)
{
	static HMODULE module;
	if (!module)
		module = LoadLibraryW(L"dxgi-backend.dll");
	return module ? GetProcAddress(module, name) : NULL;
}

/* Looks at each table of the library's factories once, as the first factory of it is made. */
static void complete_factory(void *any)
{
	IDXGIFactory7 *factory = NULL;
	if (!any || FAILED(IUnknown_QueryInterface((IUnknown *)any, &factory7_iid, (void **)&factory)))
		return;
	void **table = *(void ***)factory;
	AcquireSRWLockExclusive(&lock);
	int index = 0;
	while (index < ARRAYSIZE(seen) && seen[index] && seen[index] != table)
		++index;
	if (index < ARRAYSIZE(seen) && !seen[index])
		seen[index] = table;
	ReleaseSRWLockExclusive(&lock);
	IDXGIFactory7_Release(factory);
}

typedef HRESULT (WINAPI *create_factory)(REFIID, void **);
typedef HRESULT (WINAPI *create_factory2)(UINT, REFIID, void **);

__declspec(dllexport) HRESULT WINAPI CreateDXGIFactory(REFIID iid, void **factory)
{
	const create_factory create = (create_factory)(void *)backend("CreateDXGIFactory");
	if (!create)
		return E_FAIL;
	const HRESULT result = create(iid, factory);
	if (SUCCEEDED(result) && factory)
		complete_factory(*factory);
	return result;
}

__declspec(dllexport) HRESULT WINAPI CreateDXGIFactory1(REFIID iid, void **factory)
{
	const create_factory create = (create_factory)(void *)backend("CreateDXGIFactory1");
	if (!create)
		return E_FAIL;
	const HRESULT result = create(iid, factory);
	if (SUCCEEDED(result) && factory)
		complete_factory(*factory);
	return result;
}

__declspec(dllexport) HRESULT WINAPI CreateDXGIFactory2(UINT flags, REFIID iid, void **factory)
{
	const create_factory2 create = (create_factory2)(void *)backend("CreateDXGIFactory2");
	if (!create)
		return E_FAIL;
	const HRESULT result = create(flags, iid, factory);
	if (SUCCEEDED(result) && factory)
		complete_factory(*factory);
	return result;
}
