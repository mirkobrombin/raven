/* The composition interface a Direct2D device context gives the DirectComposition WinUI ships, by the private interface
   2ea67ed7-d42e-4c07-9dd5-a91ea23e01d2: over a bitmap of an alpha-only atlas texture it makes another view of the texture, takes the area
   about to be drawn into and then none, and what is drawn through the view lands in the texture. The factory's private interface
   6f72c0a2-6db7-46e9-9b62-b58a23f4928b makes the compositor's Direct2D device on a DXGI device through its sixteenth method, and that
   device's private interface 46fdbfea-53f8-440c-b9e2-81dfec612a72 lets its protected resources go through its seventh, leading back to
   the device. The composition interface's eleventh method clips what the context draws to a rectangle in pixels, whatever the
   transform, until it is given none. Its eighth method sets the context's target, and its sixteenth takes a batch of the compositor's own
   Direct3D drawing, an object whose fourth method renders it, which runs in its place among what the context draws. The device's private
   interface trims its caches through its sixth method within a time and a 64-bit size, saying whether it got under them. The compositor draws
   through a surface made for a subresource of a texture, which leads to the texture only through GetResource. Returns 0, or the number
   of the check that failed. */
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d2d1_3.h>

DEFINE_GUID(composition_iid, 0x2ea67ed7, 0xd42e, 0x4c07, 0x9d, 0xd5, 0xa9, 0x1e, 0xa2, 0x3e, 0x01, 0xd2);
DEFINE_GUID(device_private_iid, 0x46fdbfea, 0x53f8, 0x440c, 0xb9, 0xe2, 0x81, 0xdf, 0xec, 0x61, 0x2a, 0x72);
DEFINE_GUID(factory_private_iid, 0x6f72c0a2, 0x6db7, 0x46e9, 0x9b, 0x62, 0xb5, 0x8a, 0x23, 0xf4, 0x92, 0x8b);

typedef HRESULT (STDMETHODCALLTYPE *private_create_device)(IUnknown *, UINT, IDXGIDevice *, IUnknown **);
typedef HRESULT (STDMETHODCALLTYPE *get_dxgi_device)(IUnknown *, IDXGIDevice **);
typedef HRESULT (STDMETHODCALLTYPE *clear_protected)(IUnknown *);
typedef HRESULT (STDMETHODCALLTYPE *trim_caches)(IUnknown *, UINT, UINT64, BOOL *);

typedef struct composition composition;
typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(composition *, REFIID, void **);
	ULONG (STDMETHODCALLTYPE *AddRef)(composition *);
	ULONG (STDMETHODCALLTYPE *Release)(composition *);
	void *unused[4];
	void (STDMETHODCALLTYPE *target)(composition *, ID2D1Bitmap1 *, const void *);
	void *unused_eighth;
	void (STDMETHODCALLTYPE *drawing_area)(composition *, ID2D1Bitmap1 *, const RECT *);
	void (STDMETHODCALLTYPE *clip)(composition *, const D2D1_RECT_F *, D2D1_ANTIALIAS_MODE);
	void *unused_too;
	HRESULT (STDMETHODCALLTYPE *view)(composition *, ID2D1Bitmap1 *, const D2D1_BITMAP_PROPERTIES1 *, ID2D1Bitmap1 **);
	void *unused_after[2];
	void (STDMETHODCALLTYPE *batch)(composition *, IUnknown *);
} composition_vtbl;
struct composition {
	const composition_vtbl *lpVtbl;
};

/* A batch of Direct3D drawing: it clears the texture it is given to green and counts its renders and references. */
struct batch {
	const void *const *vtbl;
	LONG refs, renders;
	UINT scissors;
	D3D11_RECT scissor;
	ID3D11Device *device;
	ID3D11DeviceContext *immediate;
	ID3D11Texture2D *texture;
};

static HRESULT STDMETHODCALLTYPE batch_QueryInterface(struct batch *self, REFIID iid, void **out)
{
	const UINT64 *asked = (const UINT64 *)iid, *known = (const UINT64 *)&IID_IUnknown;
	if (asked[0] != known[0] || asked[1] != known[1])
		return *out = NULL, E_NOINTERFACE;
	++self->refs;
	*out = self;
	return S_OK;
}

static ULONG STDMETHODCALLTYPE batch_AddRef(struct batch *self) { return ++self->refs; }
static ULONG STDMETHODCALLTYPE batch_Release(struct batch *self) { return --self->refs; }

static HRESULT STDMETHODCALLTYPE batch_Render(struct batch *self)
{
	static const FLOAT green[4] = {0, 1, 0, 1};
	ID3D11RenderTargetView *view = NULL;
	++self->renders;
	/* The batch draws within the scissor rectangle it finds, as the compositor's rasterizer states clip to it. */
	self->scissors = 1;
	ID3D11DeviceContext_RSGetScissorRects(self->immediate, &self->scissors, &self->scissor);
	if (FAILED(ID3D11Device_CreateRenderTargetView(self->device, (ID3D11Resource *)self->texture, NULL, &view)))
		return E_FAIL;
	ID3D11DeviceContext_ClearRenderTargetView(self->immediate, view, green);
	ID3D11RenderTargetView_Release(view);
	return S_OK;
}

static const void *const batch_vtbl[] = {batch_QueryInterface, batch_AddRef, batch_Release, batch_Render};

static DWORD pixel_at(ID3D11DeviceContext *immediate, ID3D11Texture2D *staging, ID3D11Texture2D *texture, UINT x, UINT y)
{
	D3D11_MAPPED_SUBRESOURCE mapped;
	DWORD value = 0;
	ID3D11DeviceContext_CopyResource(immediate, (ID3D11Resource *)staging, (ID3D11Resource *)texture);
	if (FAILED(ID3D11DeviceContext_Map(immediate, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped)))
		return 1;
	value = *(const DWORD *)((const BYTE *)mapped.pData + mapped.RowPitch * y + x * 4);
	ID3D11DeviceContext_Unmap(immediate, (ID3D11Resource *)staging, 0);
	return value;
}

typedef HRESULT (WINAPI *create_device_function)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *, UINT, UINT,
	ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
typedef HRESULT (WINAPI *create_factory_function)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS *, void **);

int raven_entry(void)
{
	create_device_function create_device = (create_device_function)GetProcAddress(LoadLibraryW(L"d3d11.dll"), "D3D11CreateDevice");
	create_factory_function create_factory = (create_factory_function)GetProcAddress(LoadLibraryW(L"d2d1.dll"), "D2D1CreateFactory");
	ID3D11Device *device3d = NULL; ID3D11DeviceContext *immediate = NULL; IDXGIDevice *dxgi = NULL;
	ID2D1Factory1 *factory = NULL; ID2D1Device *device2d = NULL; ID2D1DeviceContext *context = NULL;
	ID3D11Texture2D *atlas = NULL, *staging = NULL;
	IDXGISurface *surface = NULL;
	ID2D1Bitmap1 *bitmap = NULL, *view = NULL;
	composition *atlases = NULL;
	if (!create_device || !create_factory || FAILED(create_device(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
		NULL, 0, D3D11_SDK_VERSION, &device3d, NULL, &immediate)) || FAILED(ID3D11Device_QueryInterface(device3d, &IID_IDXGIDevice, (void **)&dxgi)) ||
		FAILED(create_factory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory1, NULL, (void **)&factory)) ||
		FAILED(ID2D1Factory1_CreateDevice(factory, dxgi, &device2d)) ||
		FAILED(ID2D1Device_CreateDeviceContext(device2d, D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context)))
		return 1;
	if (FAILED(IUnknown_QueryInterface((IUnknown *)context, &composition_iid, (void **)&atlases)) || !atlases)
		return 2;
	D3D11_TEXTURE2D_DESC desc = {16, 16, 1, 1, DXGI_FORMAT_A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT,
		D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
	D2D1_BITMAP_PROPERTIES1 properties = {{DXGI_FORMAT_A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, 96, 96,
		D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, NULL};
	if (FAILED(ID3D11Device_CreateTexture2D(device3d, &desc, NULL, &atlas)) ||
		FAILED(ID3D11Texture2D_QueryInterface(atlas, &IID_IDXGISurface, (void **)&surface)) ||
		FAILED(ID2D1DeviceContext_CreateBitmapFromDxgiSurface(context, surface, &properties, &bitmap)))
		return 3;
	properties.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET;
	if (FAILED(atlases->lpVtbl->view(atlases, bitmap, &properties, &view)) || !view)
		return 4;
	/* GetPixelSize and GetPixelFormat, the bitmap's sixth and seventh methods, give their structures back through a pointer. */
	void *const *methods = *(void *const *const *)view;
	D2D1_SIZE_U size = {0, 0};
	D2D1_PIXEL_FORMAT format = {DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_UNKNOWN};
	((D2D1_SIZE_U *(STDMETHODCALLTYPE *)(ID2D1Bitmap1 *, D2D1_SIZE_U *))methods[5])(view, &size);
	((D2D1_PIXEL_FORMAT *(STDMETHODCALLTYPE *)(ID2D1Bitmap1 *, D2D1_PIXEL_FORMAT *))methods[6])(view, &format);
	if (size.width != 16 || size.height != 16 || format.format != DXGI_FORMAT_A8_UNORM)
		return 5;
	/* The view draws into the atlas: a clear to full coverage reaches the texture. */
	const RECT area = {0, 0, 16, 16};
	const D2D1_COLOR_F opaque = {0, 0, 0, 1};
	atlases->lpVtbl->drawing_area(atlases, view, &area);
	ID2D1DeviceContext_SetTarget(context, (void *)view);
	ID2D1RenderTarget_BeginDraw((ID2D1RenderTarget *)context);
	ID2D1RenderTarget_Clear((ID2D1RenderTarget *)context, &opaque);
	if (FAILED(ID2D1RenderTarget_EndDraw((ID2D1RenderTarget *)context, NULL, NULL)))
		return 6;
	atlases->lpVtbl->drawing_area(atlases, view, NULL);
	ID2D1DeviceContext_SetTarget(context, NULL);
	desc.Usage = D3D11_USAGE_STAGING, desc.BindFlags = 0, desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	D3D11_MAPPED_SUBRESOURCE mapped;
	if (FAILED(ID3D11Device_CreateTexture2D(device3d, &desc, NULL, &staging)))
		return 7;
	ID3D11DeviceContext_CopyResource(immediate, (ID3D11Resource *)staging, (ID3D11Resource *)atlas);
	if (FAILED(ID3D11DeviceContext_Map(immediate, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped)))
		return 8;
	const BYTE covered = ((const BYTE *)mapped.pData)[mapped.RowPitch * 5 + 7];
	ID3D11DeviceContext_Unmap(immediate, (ID3D11Resource *)staging, 0);
	if (covered != 255)
		return 9;
	ID3D11Texture2D *canvas = NULL;
	IDXGISurface *canvas_surface = NULL;
	ID2D1Bitmap1 *canvas_bitmap = NULL;
	ID2D1SolidColorBrush *white = NULL;
	const D2D1_COLOR_F light = {1, 1, 1, 1};
	D3D11_TEXTURE2D_DESC canvas_desc = {16, 16, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT,
		D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
	D2D1_BITMAP_PROPERTIES1 canvas_properties = {{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, 96, 96,
		D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, NULL};
	if (FAILED(ID3D11Device_CreateTexture2D(device3d, &canvas_desc, NULL, &canvas)) ||
		FAILED(ID3D11Texture2D_QueryInterface(canvas, &IID_IDXGISurface, (void **)&canvas_surface)) ||
		FAILED(ID2D1DeviceContext_CreateBitmapFromDxgiSurface(context, canvas_surface, &canvas_properties, &canvas_bitmap)) ||
		FAILED(ID2D1RenderTarget_CreateSolidColorBrush((ID2D1RenderTarget *)context, &light, NULL, &white)))
		return 14;
	const D2D1_RECT_F pixels = {0, 0, 4, 4}, everything = {0, 0, 16, 16};
	const D2D1_MATRIX_3X2_F twice = {2, 0, 0, 2, 0, 0}, same = {1, 0, 0, 1, 0, 0};
	ID2D1DeviceContext_SetTarget(context, (void *)canvas_bitmap);
	ID2D1RenderTarget_BeginDraw((ID2D1RenderTarget *)context);
	ID2D1RenderTarget_SetTransform((ID2D1RenderTarget *)context, &twice);
	atlases->lpVtbl->clip(atlases, &pixels, D2D1_ANTIALIAS_MODE_ALIASED);
	ID2D1RenderTarget_FillRectangle((ID2D1RenderTarget *)context, &everything, (ID2D1Brush *)white);
	atlases->lpVtbl->clip(atlases, NULL, D2D1_ANTIALIAS_MODE_ALIASED);
	ID2D1RenderTarget_SetTransform((ID2D1RenderTarget *)context, &same);
	if (FAILED(ID2D1RenderTarget_EndDraw((ID2D1RenderTarget *)context, NULL, NULL)))
		return 15;
	ID2D1DeviceContext_SetTarget(context, NULL);
	ID3D11Texture2D *canvas_staging = NULL;
	canvas_desc.Usage = D3D11_USAGE_STAGING, canvas_desc.BindFlags = 0, canvas_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	if (FAILED(ID3D11Device_CreateTexture2D(device3d, &canvas_desc, NULL, &canvas_staging)))
		return 16;
	ID3D11DeviceContext_CopyResource(immediate, (ID3D11Resource *)canvas_staging, (ID3D11Resource *)canvas);
	if (FAILED(ID3D11DeviceContext_Map(immediate, (ID3D11Resource *)canvas_staging, 0, D3D11_MAP_READ, 0, &mapped)))
		return 16;
	const DWORD inside = *(const DWORD *)((const BYTE *)mapped.pData + mapped.RowPitch * 2 + 8);
	const DWORD outside = *(const DWORD *)((const BYTE *)mapped.pData + mapped.RowPitch * 6 + 24);
	ID3D11DeviceContext_Unmap(immediate, (ID3D11Resource *)canvas_staging, 0);
	if (inside != 0xffffffff || outside)
		return 17;
	IUnknown *face = NULL, *made = NULL, *device = NULL;
	IDXGIDevice *under = NULL;
	if (FAILED(ID2D1Factory1_QueryInterface(factory, &factory_private_iid, (void **)&face)) || !face ||
		((private_create_device)(*(void ***)face)[15])(face, 4, dxgi, &made) != S_OK || !made ||
		FAILED(IUnknown_QueryInterface(made, &IID_ID2D1Device2, (void **)&device)) || !device)
		return 10;
	/* ID2D1Device2::GetDxgiDevice is the device's fifteenth method. */
	if (FAILED(((get_dxgi_device)(*(void ***)device)[14])(device, &under)) || under != dxgi)
		return 11;
	IDXGIDevice_Release(under);
	IUnknown *protection = NULL, *back = NULL;
	if (FAILED(IUnknown_QueryInterface(made, &device_private_iid, (void **)&protection)) || !protection)
		return 12;
	((clear_protected)(*(void ***)protection)[6])(protection);
	if (FAILED(IUnknown_QueryInterface(protection, &IID_ID2D1Device2, (void **)&back)) || back != device)
		return 13;
	IUnknown_Release(back);
	/* A 32-bit caller pushes the size as two words, and the method pops all of them. */
	BOOL trimmed = 7;
	ULONG_PTR before = 0, after = 0;
#ifndef _WIN64
	__asm__ volatile("movl %%esp, %0" : "=r"(before));
#endif
	HRESULT trim = ((trim_caches)(*(void ***)protection)[5])(protection, 2000, 0x280000, &trimmed);
#ifndef _WIN64
	__asm__ volatile("movl %%esp, %0" : "=r"(after));
#endif
	if (trim != S_OK || trimmed != TRUE || before != after)
		return 18;
	IUnknown_Release(protection);

	/* The eighth method sets the target as SetTarget does. */
	IUnknown *now = NULL;
	atlases->lpVtbl->target(atlases, canvas_bitmap, NULL);
	ID2D1DeviceContext_GetTarget(context, (void *)&now);
	if (now != (IUnknown *)canvas_bitmap)
		return 19;
	IUnknown_Release(now);
	/* A batch runs where it was given: over the red cleared before it, under the white filled after it. */
	struct batch batch = {batch_vtbl, 1, 0, 0, {0}, device3d, immediate, canvas};
	const D2D1_COLOR_F red = {1, 0, 0, 1};
	ID2D1RenderTarget_BeginDraw((ID2D1RenderTarget *)context);
	ID2D1RenderTarget_Clear((ID2D1RenderTarget *)context, &red);
	atlases->lpVtbl->batch(atlases, (IUnknown *)&batch);
	ID2D1RenderTarget_FillRectangle((ID2D1RenderTarget *)context, &pixels, (ID2D1Brush *)white);
	if (FAILED(ID2D1RenderTarget_EndDraw((ID2D1RenderTarget *)context, NULL, NULL)) || batch.renders != 1)
		return 20;
	ID2D1DeviceContext_SetTarget(context, NULL);
	if (pixel_at(immediate, canvas_staging, canvas, 8, 8) != 0xff00ff00 || pixel_at(immediate, canvas_staging, canvas, 2, 2) != 0xffffffff)
		return 21;
	if (batch.refs != 1 || batch.scissors != 1 || batch.scissor.left || batch.scissor.top || batch.scissor.right != 16 || batch.scissor.bottom != 16)
		return 22;
	/* Under the composition clip it finds that clip. */
	const D2D1_RECT_F corner = {2, 3, 10, 7};
	struct batch clipped = {batch_vtbl, 1, 0, 0, {0}, device3d, immediate, canvas};
	ID2D1DeviceContext_SetTarget(context, (void *)canvas_bitmap);
	ID2D1RenderTarget_BeginDraw((ID2D1RenderTarget *)context);
	atlases->lpVtbl->clip(atlases, &corner, D2D1_ANTIALIAS_MODE_ALIASED);
	atlases->lpVtbl->batch(atlases, (IUnknown *)&clipped);
	atlases->lpVtbl->clip(atlases, NULL, D2D1_ANTIALIAS_MODE_ALIASED);
	if (FAILED(ID2D1RenderTarget_EndDraw((ID2D1RenderTarget *)context, NULL, NULL)) || clipped.renders != 1 || clipped.scissors != 1 ||
		clipped.scissor.left != 2 || clipped.scissor.top != 3 || clipped.scissor.right != 10 || clipped.scissor.bottom != 7)
		return 26;
	ID2D1DeviceContext_SetTarget(context, NULL);
	/* A target over a subresource surface draws into the texture it was made for. */
	IDXGIResource1 *resource = NULL;
	IDXGISurface2 *part = NULL;
	ID2D1Bitmap1 *part_bitmap = NULL;
	if (FAILED(ID3D11Texture2D_QueryInterface(canvas, &IID_IDXGIResource1, (void **)&resource)) ||
		FAILED(IDXGIResource1_CreateSubresourceSurface(resource, 0, &part)) ||
		FAILED(ID2D1DeviceContext_CreateBitmapFromDxgiSurface(context, (IDXGISurface *)part, &canvas_properties, &part_bitmap)))
		return 23;
	const D2D1_COLOR_F blue = {0, 0, 1, 1};
	ID2D1DeviceContext_SetTarget(context, (void *)part_bitmap);
	ID2D1RenderTarget_BeginDraw((ID2D1RenderTarget *)context);
	ID2D1RenderTarget_Clear((ID2D1RenderTarget *)context, &blue);
	if (FAILED(ID2D1RenderTarget_EndDraw((ID2D1RenderTarget *)context, NULL, NULL)))
		return 24;
	ID2D1DeviceContext_SetTarget(context, NULL);
	if (pixel_at(immediate, canvas_staging, canvas, 8, 8) != 0xff0000ff)
		return 25;
	/* What is drawn before the target changes in the middle of a draw still reaches the old target, as XAML draws its text. */
	const D2D1_COLOR_F yellow = {1, 1, 0, 1};
	const D2D1_RECT_F square = {4, 4, 12, 12};
	ID2D1SolidColorBrush *paint = NULL;
	ID2D1DeviceContext_SetTarget(context, (void *)part_bitmap);
	ID2D1RenderTarget_BeginDraw((ID2D1RenderTarget *)context);
	if (FAILED(ID2D1RenderTarget_CreateSolidColorBrush((ID2D1RenderTarget *)context, &yellow, NULL, &paint)))
		return 27;
	ID2D1RenderTarget_FillRectangle((ID2D1RenderTarget *)context, &square, (ID2D1Brush *)paint);
	ID2D1DeviceContext_SetTarget(context, NULL);
	if (FAILED(ID2D1RenderTarget_EndDraw((ID2D1RenderTarget *)context, NULL, NULL)) ||
		pixel_at(immediate, canvas_staging, canvas, 8, 8) != 0xffffff00 || pixel_at(immediate, canvas_staging, canvas, 2, 2) != 0xff0000ff)
		return 27;
	/* An alpha-only texture takes one byte a pixel, as XAML's text atlas does: a row of the square reads four opaque bytes at bytes 8 to
	   11 and four clear ones at 0 to 3. */
	D3D11_TEXTURE2D_DESC alpha_desc = canvas_desc;
	D2D1_BITMAP_PROPERTIES1 alpha_properties = canvas_properties;
	ID3D11Texture2D *alpha = NULL, *alpha_staging = NULL;
	IDXGISurface *alpha_surface = NULL;
	ID2D1Bitmap1 *alpha_bitmap = NULL;
	alpha_desc.Format = alpha_properties.pixelFormat.format = DXGI_FORMAT_A8_UNORM;
	alpha_desc.Usage = D3D11_USAGE_DEFAULT, alpha_desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, alpha_desc.CPUAccessFlags = 0;
	if (FAILED(ID3D11Device_CreateTexture2D(device3d, &alpha_desc, NULL, &alpha)) ||
		FAILED(ID3D11Texture2D_QueryInterface(alpha, &IID_IDXGISurface, (void **)&alpha_surface)) ||
		FAILED(ID2D1DeviceContext_CreateBitmapFromDxgiSurface(context, alpha_surface, &alpha_properties, &alpha_bitmap)))
		return 28;
	alpha_desc.Usage = D3D11_USAGE_STAGING, alpha_desc.BindFlags = 0, alpha_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	if (FAILED(ID3D11Device_CreateTexture2D(device3d, &alpha_desc, NULL, &alpha_staging)))
		return 28;
	ID2D1DeviceContext_SetTarget(context, (void *)alpha_bitmap);
	ID2D1RenderTarget_BeginDraw((ID2D1RenderTarget *)context);
	ID2D1RenderTarget_FillRectangle((ID2D1RenderTarget *)context, &square, (ID2D1Brush *)paint);
	if (FAILED(ID2D1RenderTarget_EndDraw((ID2D1RenderTarget *)context, NULL, NULL)) ||
		pixel_at(immediate, alpha_staging, alpha, 2, 8) != 0xffffffff || pixel_at(immediate, alpha_staging, alpha, 0, 8) != 0)
		return 28;
	ID2D1DeviceContext_SetTarget(context, NULL);
	IUnknown_Release((IUnknown *)alpha_bitmap);
	IDXGISurface_Release(alpha_surface);
	ID3D11Texture2D_Release(alpha_staging);
	ID3D11Texture2D_Release(alpha);
	/* A clear stays inside the drawing area the compositor gives, even when the area is taken away and the target changed before the
	   draw ends, as XAML draws its text: the atlas keeps the white pixel the compositor put in its corner. */
	const RECT inner = {2, 2, 14, 14};
	const D2D1_COLOR_F clear = {0, 0, 0, 0};
	atlases->lpVtbl->drawing_area(atlases, view, &inner);
	ID2D1DeviceContext_SetTarget(context, (void *)view);
	ID2D1RenderTarget_BeginDraw((ID2D1RenderTarget *)context);
	ID2D1RenderTarget_Clear((ID2D1RenderTarget *)context, &clear);
	atlases->lpVtbl->drawing_area(atlases, view, NULL);
	ID2D1DeviceContext_SetTarget(context, NULL);
	if (FAILED(ID2D1RenderTarget_EndDraw((ID2D1RenderTarget *)context, NULL, NULL)))
		return 29;
	ID3D11DeviceContext_CopyResource(immediate, (ID3D11Resource *)staging, (ID3D11Resource *)atlas);
	if (FAILED(ID3D11DeviceContext_Map(immediate, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped)))
		return 29;
	const BYTE kept = ((const BYTE *)mapped.pData)[0], middle = ((const BYTE *)mapped.pData)[mapped.RowPitch * 7 + 7];
	ID3D11DeviceContext_Unmap(immediate, (ID3D11Resource *)staging, 0);
	if (kept != 255 || middle != 0)
		return 29;
	/* What the program writes into the texture with its device stays where Direct2D draws nothing, as the compositor writes the white
	   pixel of the atlas. */
	const BYTE half = 128;
	const D3D11_BOX corner_box = {0, 0, 0, 1, 1, 1};
	ID3D11DeviceContext_UpdateSubresource(immediate, (ID3D11Resource *)atlas, 0, &corner_box, &half, 1, 0);
	atlases->lpVtbl->drawing_area(atlases, view, &inner);
	ID2D1DeviceContext_SetTarget(context, (void *)view);
	ID2D1RenderTarget_BeginDraw((ID2D1RenderTarget *)context);
	ID2D1RenderTarget_Clear((ID2D1RenderTarget *)context, &opaque);
	atlases->lpVtbl->drawing_area(atlases, view, NULL);
	ID2D1DeviceContext_SetTarget(context, NULL);
	if (FAILED(ID2D1RenderTarget_EndDraw((ID2D1RenderTarget *)context, NULL, NULL)))
		return 30;
	ID3D11DeviceContext_CopyResource(immediate, (ID3D11Resource *)staging, (ID3D11Resource *)atlas);
	if (FAILED(ID3D11DeviceContext_Map(immediate, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped)))
		return 30;
	const BYTE written = ((const BYTE *)mapped.pData)[0], drawn = ((const BYTE *)mapped.pData)[mapped.RowPitch * 7 + 7];
	ID3D11DeviceContext_Unmap(immediate, (ID3D11Resource *)staging, 0);
	if (written != half || drawn != 255)
		return 30;
	ID2D1SolidColorBrush_Release(paint);
	IUnknown_Release((IUnknown *)part_bitmap);
	IDXGISurface2_Release(part);
	IDXGIResource1_Release(resource);
	IUnknown_Release(device);
	IUnknown_Release(made);
	IUnknown_Release(face);
	return 0;
}
