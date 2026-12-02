/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven DXGI component: dxgi.dll in front of the dxgi.dll Raven is given (the DXVK build in RAVEN_D3D_DIRECTORY), which it loads as
 * dxgi-backend.dll. The factories come from that library; when its factories cannot take the event set on a change of adapters, the
 * two methods of the table they share are replaced by Raven's. The adapters Raven offers do not change while a process runs, so the
 * events are kept until let go and never set. Every other name goes to the library through dxgi.def. */
#define COBJMACROS
#include <windows.h>
#include <dxgi1_6.h>

typedef HRESULT (STDMETHODCALLTYPE *register_function)(IDXGIFactory7 *, HANDLE, DWORD *);
typedef HRESULT (STDMETHODCALLTYPE *unregister_function)(IDXGIFactory7 *, DWORD);

enum { REGISTER_SLOT = 30, UNREGISTER_SLOT = 31 };

static const IID factory7_iid = {0xa4966eed, 0x76db, 0x44da, {0x84, 0xc1, 0xee, 0x9a, 0x7a, 0xfb, 0x20, 0xa8}};

/* The tables already looked at, whether or not their methods were replaced. */
static void **seen[4];
static SRWLOCK lock = SRWLOCK_INIT;

/* The events taken, each with its cookie; the handles are the component's own copies. */
struct registration {
	struct registration *next;
	DWORD cookie;
	HANDLE event;
};
static struct registration *registrations;
static DWORD last_cookie;

static FARPROC backend(const char *name)
{
	static HMODULE module;
	if (!module)
		module = LoadLibraryW(L"dxgi-backend.dll");
	return module ? GetProcAddress(module, name) : NULL;
}

static HRESULT STDMETHODCALLTYPE register_adapters_changed(IDXGIFactory7 *factory, HANDLE event, DWORD *cookie)
{
	HANDLE copy = NULL;
	if (!event || !cookie)
		return E_INVALIDARG;
	if (!DuplicateHandle(GetCurrentProcess(), event, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS))
		return HRESULT_FROM_WIN32(GetLastError());
	struct registration *entry = HeapAlloc(GetProcessHeap(), 0, sizeof *entry);
	if (!entry) {
		CloseHandle(copy);
		return E_OUTOFMEMORY;
	}
	AcquireSRWLockExclusive(&lock);
	entry->cookie = ++last_cookie;
	entry->event = copy;
	entry->next = registrations;
	registrations = entry;
	*cookie = entry->cookie;
	ReleaseSRWLockExclusive(&lock);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE unregister_adapters_changed(IDXGIFactory7 *factory, DWORD cookie)
{
	struct registration *found = NULL;
	AcquireSRWLockExclusive(&lock);
	for (struct registration **link = &registrations; *link; link = &(*link)->next)
		if ((*link)->cookie == cookie) {
			found = *link;
			*link = found->next;
			break;
		}
	ReleaseSRWLockExclusive(&lock);
	if (!found)
		return E_INVALIDARG;
	CloseHandle(found->event);
	HeapFree(GetProcessHeap(), 0, found);
	return S_OK;
}

/* Gives the factories of the library's table the event of changed adapters, once for each table, when the library's own methods say
 * they are not implemented. */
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
	if (index < ARRAYSIZE(seen) && !seen[index]) {
		seen[index] = table;
		HANDLE probe = CreateEventW(NULL, FALSE, FALSE, NULL);
		DWORD cookie = 0;
		const HRESULT result = probe ? ((register_function)table[REGISTER_SLOT])(factory, probe, &cookie) : E_FAIL;
		DWORD protection;
		if (SUCCEEDED(result))
			((unregister_function)table[UNREGISTER_SLOT])(factory, cookie);
		else if (result == E_NOTIMPL && VirtualProtect(&table[REGISTER_SLOT], 2 * sizeof(void *), PAGE_READWRITE, &protection)) {
			table[REGISTER_SLOT] = (void *)register_adapters_changed;
			table[UNREGISTER_SLOT] = (void *)unregister_adapters_changed;
			VirtualProtect(&table[REGISTER_SLOT], 2 * sizeof(void *), protection, &protection);
		}
		if (probe)
			CloseHandle(probe);
	}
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
