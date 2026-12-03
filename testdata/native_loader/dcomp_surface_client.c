// DirectComposition surfaces as the Windows App SDK's compositor uses them: a surface factory over a Direct3D device, a surface drawn
// between BeginDraw and EndDraw through the texture it hands out, shown as the content of a visual at its own size, and a virtual
// surface resized. The exit code names the first check that failed.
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

enum { DEVICE_COMMIT = 3, DEVICE_VISUAL = 6, DEVICE_FACTORY = 7, DEVICE_TARGET = 24 };
enum { FACTORY_SURFACE = 3, FACTORY_VIRTUAL = 4 };
enum { SURFACE_BEGIN = 3, SURFACE_END, SURFACE_SUSPEND, SURFACE_RESUME, SURFACE_SCROLL, SURFACE_RESIZE, SURFACE_TRIM };
enum { VISUAL_OFFSET_X = 4, VISUAL_OFFSET_Y = 6, VISUAL_CONTENT = 15 };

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

