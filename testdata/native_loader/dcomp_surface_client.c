// DirectComposition surfaces as the Windows App SDK's compositor uses them: a surface factory over a Direct3D device, a surface drawn
// between BeginDraw and EndDraw through the texture it hands out, shown as the content of a visual at its own size, and a virtual
// surface resized. Another device shows a surface through a target opened from a shared handle, inside the visual the first device
// opened from it, and its commit alone brings it to the window. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>

static const GUID iid_desktop = {0x5f4633fe, 0x1e08, 0x4cb8, {0x8c, 0x75, 0xce, 0x24, 0x33, 0x3f, 0x56, 0x02}};
static const GUID iid_surface = {0xbb8a4953, 0x2c99, 0x4f5a, {0x96, 0xf5, 0x48, 0x19, 0x02, 0x7f, 0xa3, 0xac}};
static const GUID iid_virtual_surface = {0xae471c51, 0x5f53, 0x4a24, {0x8d, 0x3e, 0xd0, 0xc3, 0x9c, 0x30, 0xb3, 0xf0}};
static const GUID iid_shared = {0xd14b6158, 0xc3fa, 0x4bce, {0x9c, 0x1f, 0xb6, 0x1d, 0x86, 0x65, 0xea, 0xb0}};
static const GUID iid_target = {0xeacdd04c, 0x117e, 0x4e17, {0x88, 0xf4, 0xd1, 0xb1, 0x2b, 0x0e, 0x3d, 0x89}};
static const GUID iid_visual = {0x4d93059d, 0x097b, 0x4651, {0x9a, 0x60, 0xf0, 0xf2, 0x51, 0x16, 0xe2, 0xf3}};

#define SURFACE_BEING_RENDERED ((HRESULT)0x88980801)
#define SURFACE_NOT_BEING_RENDERED ((HRESULT)0x88980802)

typedef struct object {
	void **vtbl;
} object;

typedef HRESULT (WINAPI *create_device)(void *, const GUID *, void **);
typedef HRESULT (WINAPI *create_d3d)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *, UINT, UINT, ID3D11Device **,
	D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
typedef HRESULT (WINAPI *query_method)(object *, const GUID *, object **);
typedef ULONG (WINAPI *release_method)(object *);
typedef HRESULT (WINAPI *plain_method)(object *);
typedef HRESULT (WINAPI *factory_method)(object *, IUnknown *, object **);
typedef HRESULT (WINAPI *surface_method)(object *, UINT, UINT, DXGI_FORMAT, DXGI_ALPHA_MODE, object **);
typedef HRESULT (WINAPI *begin_method)(object *, const RECT *, const GUID *, void **, POINT *);
typedef HRESULT (WINAPI *resize_method)(object *, UINT, UINT);
typedef HRESULT (WINAPI *trim_method)(object *, const RECT *, UINT);
typedef HRESULT (WINAPI *target_method)(object *, HWND, BOOL, object **);
typedef HRESULT (WINAPI *make_method)(object *, object **);
typedef HRESULT (WINAPI *offset_method)(object *, float);
typedef HRESULT (WINAPI *child_method)(object *, object *);
typedef HRESULT (WINAPI *add_method)(object *, object *, BOOL, object *);
typedef HRESULT (WINAPI *create_handle)(HANDLE *);
typedef HRESULT (WINAPI *open_method)(object *, HANDLE, const GUID *, object **);

enum { DEVICE_COMMIT = 3, DEVICE_VISUAL = 6, DEVICE_FACTORY = 7, DEVICE_TARGET = 24 };
enum { FACTORY_SURFACE = 3, FACTORY_VIRTUAL = 4 };
enum { SURFACE_BEGIN = 3, SURFACE_END, SURFACE_SUSPEND, SURFACE_RESUME, SURFACE_SCROLL, SURFACE_RESIZE, SURFACE_TRIM };
enum { VISUAL_OFFSET_X = 4, VISUAL_OFFSET_Y = 6, VISUAL_CONTENT = 15, VISUAL_ADD = 16 };
enum { SHARED_OPEN = 29 };

static HRESULT query(object *self, const GUID *iid, object **out) { return ((query_method)self->vtbl[0])(self, iid, out); }
static ULONG release(object *self) { return ((release_method)self->vtbl[2])(self); }
static HRESULT call(object *self, int slot) { return ((plain_method)self->vtbl[slot])(self); }

static void pump(DWORD milliseconds)
{
	const DWORD started = GetTickCount();
	MSG message;
	while (GetTickCount() - started < milliseconds) {
		while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
		Sleep(5);
	}
}

static BOOL matches(COLORREF value, BYTE red, BYTE green, BYTE blue)
{
	const int r = GetRValue(value) - red, g = GetGValue(value) - green, b = GetBValue(value) - blue;
	return r >= -3 && r <= 3 && g >= -3 && g <= 3 && b >= -3 && b <= 3;
}

/* Fills the texture a draw handed out with a colour, at the offset it gave. */
static BOOL fill(ID3D11Device *device, ID3D11DeviceContext *context, ID3D11Texture2D *texture, const FLOAT *color)
{
	ID3D11RenderTargetView *view = NULL;
	if (FAILED(ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)texture, NULL, &view)))
		return FALSE;
	ID3D11DeviceContext_ClearRenderTargetView(context, view, color);
	ID3D11RenderTargetView_Release(view);
	return TRUE;
}

int raven_entry(void)
{
	HMODULE library = LoadLibraryW(L"dcomp.dll"), d3d11 = LoadLibraryW(L"d3d11.dll");
	create_device create = library ? (create_device)GetProcAddress(library, "DCompositionCreateDevice2") : NULL;
	create_d3d make_d3d = d3d11 ? (create_d3d)GetProcAddress(d3d11, "D3D11CreateDevice") : NULL;
	ID3D11Device *d3d = NULL;
	ID3D11DeviceContext *context = NULL;
	if (!create || !make_d3d || FAILED(make_d3d(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
		D3D11_SDK_VERSION, &d3d, NULL, &context)))
		return 1;
	object *device = NULL, *factory = NULL, *none = (object *)1;
	if (create(NULL, &iid_desktop, (void **)&device) != S_OK || !device)
		return 2;
	if (((factory_method)device->vtbl[DEVICE_FACTORY])(device, NULL, &none) != E_INVALIDARG || none)
		return 3;
	if (((factory_method)device->vtbl[DEVICE_FACTORY])(device, (IUnknown *)d3d, &factory) != S_OK || !factory)
		return 4;

	object *surface = NULL, *same = NULL;
	if (((surface_method)factory->vtbl[FACTORY_SURFACE])(factory, 16, 16, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface) !=
		S_OK || query(surface, &iid_surface, &same) != S_OK)
		return 5;
	release(same);
	if (call(surface, SURFACE_END) != SURFACE_NOT_BEING_RENDERED)
		return 6;
	ID3D11Texture2D *texture = NULL, *again = NULL;
	POINT offset = {-1, -1};
	const RECT outside = {8, 8, 20, 20};
	if (((begin_method)surface->vtbl[SURFACE_BEGIN])(surface, &outside, &IID_ID3D11Texture2D, (void **)&texture, &offset) != E_INVALIDARG || texture)
		return 7;
	if (((begin_method)surface->vtbl[SURFACE_BEGIN])(surface, NULL, &IID_ID3D11Texture2D, (void **)&texture, &offset) != S_OK || !texture ||
		offset.x != 0 || offset.y != 0)
		return 8;
	if (((begin_method)surface->vtbl[SURFACE_BEGIN])(surface, NULL, &IID_ID3D11Texture2D, (void **)&again, &offset) != SURFACE_BEING_RENDERED)
		return 9;
	D3D11_TEXTURE2D_DESC desc;
	ID3D11Texture2D_GetDesc(texture, &desc);
	static const FLOAT red[4] = {1, 0, 0, 1};
	if (desc.Width < 16 || desc.Height < 16 || desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM)
		return 10;
	if (call(surface, SURFACE_SUSPEND) != S_OK || call(surface, SURFACE_RESUME) != S_OK || call(surface, SURFACE_END) != S_OK)
		return 11;
	/* What a program's device draws shows at the next commit, even when the device only runs it after EndDraw, as a compositor that
	   batches its drawing does. */
	if (!fill(d3d, context, texture, red))
		return 10;
	ID3D11Texture2D_Release(texture);
	/* A draw of part of the surface says where in the texture that part is. */
	const RECT right_half = {8, 0, 16, 16};
	IDXGISurface *part = NULL;
	if (((begin_method)surface->vtbl[SURFACE_BEGIN])(surface, &right_half, &IID_IDXGISurface, (void **)&part, &offset) != S_OK || !part ||
		offset.x != 8 || offset.y != 0)
		return 12;
	IDXGISurface_Release(part);
	if (call(surface, SURFACE_END) != S_OK)
		return 13;

	WNDCLASSW type = {0};
	type.lpfnWndProc = DefWindowProcW;
	type.hInstance = GetModuleHandleW(NULL);
	type.hbrBackground = GetStockObject(WHITE_BRUSH);
	type.lpszClassName = L"RavenDCompSurface";
	RegisterClassW(&type);
	HWND window = CreateWindowExW(0, type.lpszClassName, L"surface", WS_POPUP | WS_VISIBLE, 40, 40, 48, 48, NULL, NULL, type.hInstance, NULL);
	if (!window)
		return 14;
	UpdateWindow(window);
	object *target = NULL, *visual = NULL;
	if (((target_method)device->vtbl[DEVICE_TARGET])(device, window, TRUE, &target) != S_OK ||
		((make_method)device->vtbl[DEVICE_VISUAL])(device, &visual) != S_OK)
		return 15;
	if (((offset_method)visual->vtbl[VISUAL_OFFSET_X])(visual, 8) != S_OK || ((offset_method)visual->vtbl[VISUAL_OFFSET_Y])(visual, 8) != S_OK ||
		((child_method)visual->vtbl[VISUAL_CONTENT])(visual, surface) != S_OK || ((child_method)target->vtbl[3])(target, visual) != S_OK ||
		call(device, DEVICE_COMMIT) != S_OK)
		return 16;
	pump(300);
	HDC dc = GetDC(window);
	const COLORREF shown = GetPixel(dc, 12, 12), past = GetPixel(dc, 30, 30);
	ReleaseDC(window, dc);
	if (!matches(shown, 255, 0, 0))
		return 17;
	/* The content shows at its own size: past its 16 pixels the window shows what it paints. */
	if (!matches(past, 255, 255, 255))
		return 18;

	object *grown = NULL, *virtual_face = NULL;
	if (((surface_method)factory->vtbl[FACTORY_VIRTUAL])(factory, 8, 8, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &grown) != S_OK ||
		query(grown, &iid_virtual_surface, &virtual_face) != S_OK)
		return 19;
	if (((resize_method)grown->vtbl[SURFACE_RESIZE])(grown, 32, 24) != S_OK || ((trim_method)grown->vtbl[SURFACE_TRIM])(grown, NULL, 0) != S_OK)
		return 20;
	const RECT corner = {16, 8, 32, 24};
	if (((begin_method)grown->vtbl[SURFACE_BEGIN])(grown, &corner, &IID_ID3D11Texture2D, (void **)&texture, &offset) != S_OK || !texture)
		return 21;
	ID3D11Texture2D_GetDesc(texture, &desc);
	ID3D11Texture2D_Release(texture);
	if (desc.Width < 32 || desc.Height < 24 || call(grown, SURFACE_END) != S_OK)
		return 22;

	/* The first device shows the shared visual 16 pixels right of the surface; the second fills it with green and commits alone. */
	create_handle shared_handle = (create_handle)GetProcAddress(library, MAKEINTRESOURCEA(1040));
	object *shared = NULL, *host = NULL, *other = NULL, *other_shared = NULL, *hosted = NULL, *other_factory = NULL, *green = NULL, *inside = NULL;
	HANDLE handle = NULL;
	if (!shared_handle || shared_handle(&handle) != S_OK || query(device, &iid_shared, &shared) != S_OK ||
		((open_method)shared->vtbl[SHARED_OPEN])(shared, handle, &iid_visual, &host) != S_OK ||
		((offset_method)host->vtbl[VISUAL_OFFSET_X])(host, 16) != S_OK || ((add_method)visual->vtbl[VISUAL_ADD])(visual, host, TRUE, NULL) != S_OK ||
		call(device, DEVICE_COMMIT) != S_OK)
		return 23;
	if (create(NULL, &iid_desktop, (void **)&other) != S_OK || query(other, &iid_shared, &other_shared) != S_OK ||
		((open_method)other_shared->vtbl[SHARED_OPEN])(other_shared, handle, &iid_target, &hosted) != S_OK ||
		((factory_method)other->vtbl[DEVICE_FACTORY])(other, (IUnknown *)d3d, &other_factory) != S_OK ||
		((surface_method)other_factory->vtbl[FACTORY_SURFACE])(other_factory, 8, 8, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &green) !=
			S_OK)
		return 24;
	static const FLOAT green_color[4] = {0, 1, 0, 1};
	if (((begin_method)green->vtbl[SURFACE_BEGIN])(green, NULL, &IID_ID3D11Texture2D, (void **)&texture, &offset) != S_OK ||
		!fill(d3d, context, texture, green_color))
		return 25;
	ID3D11Texture2D_Release(texture);
	if (call(green, SURFACE_END) != S_OK || ((make_method)other->vtbl[DEVICE_VISUAL])(other, &inside) != S_OK ||
		((child_method)inside->vtbl[VISUAL_CONTENT])(inside, green) != S_OK || ((child_method)hosted->vtbl[3])(hosted, inside) != S_OK ||
		call(other, DEVICE_COMMIT) != S_OK)
		return 26;
	pump(300);
	dc = GetDC(window);
	const COLORREF hosted_pixel = GetPixel(dc, 28, 12);
	ReleaseDC(window, dc);
	if (!matches(hosted_pixel, 0, 255, 0))
		return 27;
	release(inside);
	release(green);
	release(other_factory);
	release(hosted);
	release(other_shared);
	release(other);
	release(host);
	release(shared);
	CloseHandle(handle);

	release(virtual_face);
	release(grown);
	release(visual);
	release(target);
	DestroyWindow(window);
	release(surface);
	release(factory);
	release(device);
	ID3D11DeviceContext_Release(context);
	ID3D11Device_Release(d3d);
	return 0;
}
