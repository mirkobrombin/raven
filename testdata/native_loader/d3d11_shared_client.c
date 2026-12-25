/* A texture one Direct3D 11 device shares with another by an NT handle (IDXGIResource1::CreateSharedHandle) and by a global handle
   (IDXGIResource::GetSharedHandle): the first device clears it, the second reads the color back. The exit code names the failed check. */
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>

typedef HRESULT (WINAPI *create_device_function)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *, UINT, UINT,
	ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);

/* A 4x4 render target the first device clears to the color, waiting until the device is done with it; null when any step fails. */
static ID3D11Texture2D *cleared_texture(ID3D11Device *device, ID3D11DeviceContext *context, UINT misc, const float color[4])
{
	D3D11_TEXTURE2D_DESC desc = {4, 4, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT,
		D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, misc};
	ID3D11Texture2D *texture = NULL;
	ID3D11RenderTargetView *view = NULL;
	ID3D11Query *query = NULL;
	BOOL done = FALSE;
	if (FAILED(ID3D11Device_CreateTexture2D(device, &desc, NULL, &texture)) ||
		FAILED(ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)texture, NULL, &view)) ||
		FAILED(ID3D11Device_CreateQuery(device, (&(D3D11_QUERY_DESC){D3D11_QUERY_EVENT, 0}), &query)))
		return NULL;
	ID3D11DeviceContext_ClearRenderTargetView(context, view, color);
	ID3D11DeviceContext_End(context, (ID3D11Asynchronous *)query);
	ID3D11DeviceContext_Flush(context);
	for (int tries = 0; tries < 2000 && ID3D11DeviceContext_GetData(context, (ID3D11Asynchronous *)query, &done, sizeof done, 0) != S_OK; ++tries)
		Sleep(1);
	ID3D11Query_Release(query);
	ID3D11RenderTargetView_Release(view);
	return done ? texture : NULL;
}

/* The first texel of a texture the second device opened, read through a staging copy; 0 when it cannot be read. */
static UINT32 first_texel(ID3D11Device *device, ID3D11DeviceContext *context, ID3D11Texture2D *texture)
{
	D3D11_TEXTURE2D_DESC desc;
	ID3D11Texture2D *staging = NULL;
	D3D11_MAPPED_SUBRESOURCE mapped;
	UINT32 texel = 0;
	ID3D11Texture2D_GetDesc(texture, &desc);
	if (desc.Width != 4 || desc.Height != 4 || desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM) return 0;
	desc.Usage = D3D11_USAGE_STAGING;
	desc.BindFlags = desc.MiscFlags = 0;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	if (FAILED(ID3D11Device_CreateTexture2D(device, &desc, NULL, &staging)))
		return 0;
	ID3D11DeviceContext_CopyResource(context, (ID3D11Resource *)staging, (ID3D11Resource *)texture);
	if (SUCCEEDED(ID3D11DeviceContext_Map(context, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped))) {
		texel = *(const UINT32 *)mapped.pData;
		ID3D11DeviceContext_Unmap(context, (ID3D11Resource *)staging, 0);
	}
	ID3D11Texture2D_Release(staging);
	ID3D11Texture2D_Release(texture);
	return texel;
}

/* IDirect3DDxgiInterfaceAccess, which the headers here lack. */
typedef struct access access;
struct access {
	struct {
		HRESULT (STDMETHODCALLTYPE *QueryInterface)(access *, REFIID, void **);
		ULONG (STDMETHODCALLTYPE *AddRef)(access *);
		ULONG (STDMETHODCALLTYPE *Release)(access *);
		HRESULT (STDMETHODCALLTYPE *GetInterface)(access *, REFIID, void **);
	} *table;
};

/* The faces of the Windows Runtime a device and a surface get, which give back what they stand for. */
static BOOL runtime_faces(ID3D11Device *device, ID3D11Texture2D *texture)
{
	static const IID access_face = {0xa9b3d012, 0x3df2, 0x4ee3, {0xb8, 0xd1, 0x86, 0x95, 0xf4, 0x57, 0xd3, 0xc1}};
	const HMODULE library = GetModuleHandleW(L"d3d11.dll");
	HRESULT (WINAPI *const wrap_device)(IDXGIDevice *, IUnknown **) = (void *)GetProcAddress(library, "CreateDirect3D11DeviceFromDXGIDevice");
	HRESULT (WINAPI *const wrap_surface)(IDXGISurface *, IUnknown **) = (void *)GetProcAddress(library, "CreateDirect3D11SurfaceFromDXGISurface");
	IDXGIDevice *dxgi_device;
	IDXGISurface *surface;
	IUnknown *face;
	access *opening;
	ID3D11Device *same_device;
	ID3D11Texture2D *same_texture;
	if (!wrap_device || !wrap_surface || FAILED(ID3D11Device_QueryInterface(device, &IID_IDXGIDevice, (void **)&dxgi_device)) ||
		FAILED(wrap_device(dxgi_device, &face)) || FAILED(IUnknown_QueryInterface(face, &access_face, (void **)&opening)) ||
		FAILED(opening->table->GetInterface(opening, &IID_ID3D11Device, (void **)&same_device)) || same_device != device)
		return FALSE;
	opening->table->Release(opening);
	IUnknown_Release(face);
	if (FAILED(ID3D11Texture2D_QueryInterface(texture, &IID_IDXGISurface, (void **)&surface)) || FAILED(wrap_surface(surface, &face)) ||
		FAILED(IUnknown_QueryInterface(face, &access_face, (void **)&opening)) ||
		FAILED(opening->table->GetInterface(opening, &IID_ID3D11Texture2D, (void **)&same_texture)) || same_texture != texture)
		return FALSE;
	opening->table->Release(opening);
	return !IUnknown_Release(face);
}

int raven_entry(void)
{
	static const float red[4] = {1, 0, 0, 1}, blue[4] = {0, 0, 1, 1};
	create_device_function create = (create_device_function)GetProcAddress(LoadLibraryW(L"d3d11.dll"), "D3D11CreateDevice");
	ID3D11Device *first = NULL, *second = NULL;
	ID3D11Device1 *opener = NULL;
	ID3D11DeviceContext *first_context = NULL, *second_context = NULL;
	ID3D11Texture2D *named = NULL, *global = NULL, *opened = NULL;
	IDXGIResource1 *resource = NULL;
	IDXGIResource *legacy = NULL;
	HANDLE handle = NULL, global_handle = NULL;
	if (!create || FAILED(create(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &first, NULL, &first_context)) ||
		FAILED(create(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &second, NULL, &second_context)) ||
		FAILED(ID3D11Device_QueryInterface(second, &IID_ID3D11Device1, (void **)&opener)))
		return 1;
	/* An NT handle, which the second device opens as the texture it names, also after the creator released the texture. */
	if (!(named = cleared_texture(first, first_context, D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED, red)))
		return 2;
	if (FAILED(ID3D11Texture2D_QueryInterface(named, &IID_IDXGIResource1, (void **)&resource)) ||
		FAILED(IDXGIResource1_CreateSharedHandle(resource, NULL, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, NULL, &handle)) || !handle)
		return 3;
	if (FAILED(ID3D11Device1_OpenSharedResource1(opener, handle, &IID_ID3D11Texture2D, (void **)&opened)) ||
		first_texel(second, second_context, opened) != 0xffff0000)
		return 4;
	IDXGIResource1_Release(resource);
	ID3D11Texture2D_Release(named);
	if (FAILED(ID3D11Device1_OpenSharedResource1(opener, handle, &IID_ID3D11Texture2D, (void **)&opened)) ||
		first_texel(second, second_context, opened) != 0xffff0000)
		return 5;
	if (!CloseHandle(handle))
		return 6;
	/* A global handle, which is no handle of the process: the second device opens it by its number. */
	if (!(global = cleared_texture(first, first_context, D3D11_RESOURCE_MISC_SHARED, blue)) ||
		FAILED(ID3D11Texture2D_QueryInterface(global, &IID_IDXGIResource, (void **)&legacy)) ||
		FAILED(IDXGIResource_GetSharedHandle(legacy, &global_handle)) || !global_handle)
		return 7;
	if (FAILED(ID3D11Device_OpenSharedResource(second, global_handle, &IID_ID3D11Texture2D, (void **)&opened)) ||
		first_texel(second, second_context, opened) != 0xff0000ff)
		return 8;
	if (!(opened = cleared_texture(second, second_context, 0, red)) || !runtime_faces(second, opened))
		return 9;
	return 0;
}
