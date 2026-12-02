/* The event a DXGI factory sets when the system's adapters change: it takes one and gives back a cookie, refuses one that is missing,
   lets it go by the cookie once, and leaves it unset while the adapters stay the same. The other names of dxgi.dll are still there.
   Returns 0, or the number of the check that failed. */
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <dxgi1_6.h>

typedef HRESULT (WINAPI *create_factory_function)(REFIID, void **);

int raven_entry(void)
{
	HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
	create_factory_function create = dxgi ? (create_factory_function)GetProcAddress(dxgi, "CreateDXGIFactory1") : NULL;
	IDXGIFactory7 *factory = NULL;
	if (!create || FAILED(create(&IID_IDXGIFactory7, (void **)&factory)) || !factory)
		return 1;
	HANDLE event = CreateEventW(NULL, FALSE, FALSE, NULL);
	DWORD cookie = 0, other = 0;
	if (IDXGIFactory7_RegisterAdaptersChangedEvent(factory, event, &cookie) != S_OK)
		return 2;
	if (SUCCEEDED(IDXGIFactory7_RegisterAdaptersChangedEvent(factory, NULL, &other)) ||
		SUCCEEDED(IDXGIFactory7_RegisterAdaptersChangedEvent(factory, event, NULL)))
		return 3;
	if (IDXGIFactory7_RegisterAdaptersChangedEvent(factory, event, &other) != S_OK || other == cookie)
		return 4;
	if (WaitForSingleObject(event, 0) != WAIT_TIMEOUT)
		return 5;
	if (IDXGIFactory7_UnregisterAdaptersChangedEvent(factory, cookie) != S_OK ||
		SUCCEEDED(IDXGIFactory7_UnregisterAdaptersChangedEvent(factory, cookie)) ||
		IDXGIFactory7_UnregisterAdaptersChangedEvent(factory, other) != S_OK)
		return 6;
	if (!GetProcAddress(dxgi, "DXGIGetDebugInterface1") || !GetProcAddress(dxgi, "DXGIDeclareAdapterRemovalSupport") ||
		!GetProcAddress(dxgi, "CreateDXGIFactory2") || !GetProcAddress(dxgi, "CreateDXGIFactory"))
		return 7;
	CloseHandle(event);
	IDXGIFactory7_Release(factory);
	return 0;
}
