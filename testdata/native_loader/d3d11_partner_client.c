/* The partner a Direct3D 11 device gives the DirectComposition WinUI ships, by the private interface 26c5dc23-e49c-4b0a-8f79-e7b1ac804d32:
   every interface of the device answers it, the partner's first method of its own succeeds, the partner leads back to the device, and
   the device's public interfaces still answer. Returns 0, or the number of the check that failed. */
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <d3d11_1.h>

DEFINE_GUID(partner_iid, 0x26c5dc23, 0xe49c, 0x4b0a, 0x8f, 0x79, 0xe7, 0xb1, 0xac, 0x80, 0x4d, 0x32);

typedef struct partner partner;
typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(partner *, REFIID, void **);
	ULONG (STDMETHODCALLTYPE *AddRef)(partner *);
	ULONG (STDMETHODCALLTYPE *Release)(partner *);
	HRESULT (STDMETHODCALLTYPE *first)(partner *);
} partner_vtbl;
struct partner {
	const partner_vtbl *lpVtbl;
};

typedef HRESULT (WINAPI *create_device_function)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *, UINT, UINT,
	ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);

int raven_entry(void)
{
	create_device_function create = (create_device_function)GetProcAddress(LoadLibraryW(L"d3d11.dll"), "D3D11CreateDevice");
	ID3D11Device *device = NULL;
	ID3D11Device1 *device1 = NULL;
	IDXGIDevice *dxgi = NULL;
	IUnknown *identity = NULL, *back = NULL;
	partner *from_device = NULL, *from_dxgi = NULL;
	if (!create || FAILED(create(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &device, NULL, NULL)))
		return 1;
	if (FAILED(ID3D11Device_QueryInterface(device, &partner_iid, (void **)&from_device)) || !from_device)
		return 2;
	if (FAILED(ID3D11Device_QueryInterface(device, &IID_IDXGIDevice, (void **)&dxgi)) ||
		FAILED(IDXGIDevice_QueryInterface(dxgi, &partner_iid, (void **)&from_dxgi)) || !from_dxgi)
		return 3;
	if (from_device->lpVtbl->first(from_device) != S_OK || from_dxgi->lpVtbl->first(from_dxgi) != S_OK)
		return 4;
	if (FAILED(ID3D11Device_QueryInterface(device, &IID_IUnknown, (void **)&identity)) ||
		FAILED(from_device->lpVtbl->QueryInterface(from_device, &IID_IUnknown, (void **)&back)) || back != identity)
		return 5;
	if (FAILED(from_dxgi->lpVtbl->QueryInterface(from_dxgi, &IID_ID3D11Device1, (void **)&device1)))
		return 6;
	ID3D11Device1_Release(device1);
	IUnknown_Release(back);
	IUnknown_Release(identity);
	from_dxgi->lpVtbl->Release(from_dxgi);
	from_device->lpVtbl->Release(from_device);
	IDXGIDevice_Release(dxgi);
	return ID3D11Device_Release(device) == 0 ? 0 : 7;
}
