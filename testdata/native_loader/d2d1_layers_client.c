/* A brush gives the opacity of what is drawn: of a layer's content, where it lies in the space the layer was pushed in, and of a shape
   filled from a bitmap. Masks lie in one another, and a target on a WIC bitmap draws over what the bitmap holds. The exit code names the first
   check that failed. */
#define INITGUID
#define COBJMACROS
#include <float.h>
#include <windows.h>
#include <d2d1.h>
#include <wincodec.h>

typedef HRESULT (WINAPI *create_function)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS *, void **);

static const D2D1_MATRIX_3X2_F still = {{{1, 0, 0, 1, 0, 0}}};
static IWICBitmap *pixels;
static ID2D1RenderTarget *target;

/* The alpha of a pixel of the target, whose color is red alone. */
static int alpha(int x, int y)
{
	const WICRect one = {x, y, 1, 1};
	BYTE bgra[4] = {0};
	if (FAILED(IWICBitmap_CopyPixels(pixels, &one, 4, 4, bgra)) || bgra[0] || bgra[1] || bgra[2] != bgra[3])
		return -1;
	return bgra[3];
}

static BOOL near_to(int value, int wanted) { return value >= wanted - 3 && value <= wanted + 3; }

static void begin(void)
{
	static const D2D1_COLOR_F clear;
	ID2D1RenderTarget_BeginDraw(target);
	ID2D1RenderTarget_SetTransform(target, &still);
	ID2D1RenderTarget_Clear(target, &clear);
}

static void push(ID2D1Brush *brush, float opacity)
{
	const D2D1_LAYER_PARAMETERS layer = {{-64, 0, 64, 8}, NULL, D2D1_ANTIALIAS_MODE_ALIASED, still, opacity, brush};
	ID2D1RenderTarget_PushLayer(target, &layer, NULL);
}

static void push_mask(ID2D1RectangleGeometry *mask, const D2D1_MATRIX_3X2_F *transform)
{
	const D2D1_LAYER_PARAMETERS layer = {{-FLT_MAX, -FLT_MAX, FLT_MAX, FLT_MAX}, (ID2D1Geometry *)mask, D2D1_ANTIALIAS_MODE_ALIASED, *transform, 1, NULL};
	ID2D1RenderTarget_PushLayer(target, &layer, NULL);
}

/* A mask from 16 to 48, and in it one so thin that nothing would be left of it but for the transform of the target, from 24 to 64. */
static BOOL masks_meet(ID2D1RectangleGeometry *square, ID2D1Brush *paint)
{
	static const D2D1_MATRIX_3X2_F wide = {{{8, 0, 0, 2, 0, 0}}}, aside = {{{1, 0, 0, 1, 16, 0}}}, thin = {{{1e-4f, 0, 0, 2, 0, 0}}}, large = {{{1e5f, 0, 0, 1, 24, 0}}};
	static const D2D1_RECT_F all = {0, 0, 64, 8};
	for (int both = 1; both >= 0; --both) {
		begin();
		ID2D1RenderTarget_SetTransform(target, &aside);
		push_mask(square, &wide);
		ID2D1RenderTarget_SetTransform(target, &large);
		push_mask(square, &thin);
		ID2D1RenderTarget_SetTransform(target, &still);
		if (both)
			ID2D1RenderTarget_FillRectangle(target, &all, paint);
		ID2D1RenderTarget_PopLayer(target);
		/* Without the thin one the whole of the other shows. */
		if (!both)
			ID2D1RenderTarget_FillRectangle(target, &all, paint);
		ID2D1RenderTarget_PopLayer(target);
		if (ID2D1RenderTarget_EndDraw(target, NULL, NULL) || alpha(14, 4) || alpha(20, 4) != (both ? 0 : 255) || alpha(26, 4) != 255 || alpha(46, 7) != 255 || alpha(50, 4))
			return FALSE;
	}
	return TRUE;
}

static BOOL set_pixel(IWICBitmap *bitmap, int x, int y, UINT32 color)
{
	const WICRect one = {x, y, 1, 1};
	IWICBitmapLock *lock;
	UINT size;
	BYTE *bytes;
	if (FAILED(IWICBitmap_Lock(bitmap, &one, WICBitmapLockWrite, &lock)))
		return FALSE;
	const BOOL written = SUCCEEDED(IWICBitmapLock_GetDataPointer(lock, &size, &bytes)) && size >= 4;
	if (written)
		*(UINT32 *)bytes = color;
	IWICBitmapLock_Release(lock);
	return written;
}

static UINT32 pixel_of(IWICBitmap *bitmap, int x, int y)
{
	const WICRect one = {x, y, 1, 1};
	UINT32 color = 0;
	IWICBitmap_CopyPixels(bitmap, &one, 4, 4, (BYTE *)&color);
	return color;
}

/* What the bitmap holds before the target is made, and what the program writes to it between two drawings, stays where nothing is drawn. */
static BOOL keeps_pixels(IWICImagingFactory *imaging, ID2D1Factory *factory, const D2D1_RENDER_TARGET_PROPERTIES *properties)
{
	static const D2D1_RECT_F left = {0, 0, 4, 4};
	static const D2D1_COLOR_F red = {1, 0, 0, 1};
	ID2D1RenderTarget *over;
	ID2D1SolidColorBrush *paint;
	IWICBitmap *held;
	if (FAILED(IWICImagingFactory_CreateBitmap(imaging, 8, 4, &GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &held)) || !set_pixel(held, 6, 1, 0xff102030) ||
		!set_pixel(held, 2, 2, 0xff00ff00) || FAILED(ID2D1Factory_CreateWicBitmapRenderTarget(factory, held, properties, &over)) ||
		FAILED(ID2D1RenderTarget_CreateSolidColorBrush(over, &red, NULL, &paint)))
		return FALSE;
	for (int round = 0; round < 2; ++round) {
		ID2D1RenderTarget_BeginDraw(over);
		ID2D1RenderTarget_FillRectangle(over, &left, (ID2D1Brush *)paint);
		if (ID2D1RenderTarget_EndDraw(over, NULL, NULL) || pixel_of(held, 6, 1) != 0xff102030 || pixel_of(held, 2, 2) != 0xffff0000 ||
			pixel_of(held, 5, 3) != (round ? 0x80400000 : 0) || !set_pixel(held, 5, 3, 0x80400000))
			return FALSE;
	}
	ID2D1SolidColorBrush_Release(paint);
	ID2D1RenderTarget_Release(over);
	IWICBitmap_Release(held);
	return TRUE;
}

/* Whether a transformed geometry and a group made while a path is being written take on what it holds once closed. */
static BOOL follows_path(ID2D1Factory *factory)
{
	static const D2D1_MATRIX_3X2_F twice = {{{2, 0, 0, 2, 10, 0}}};
	static const D2D1_POINT_2F corners[2] = {{8, 0}, {8, 4}}, start;
	ID2D1PathGeometry *path;
	ID2D1GeometrySink *sink;
	ID2D1TransformedGeometry *moved;
	ID2D1GeometryGroup *group;
	ID2D1Geometry *member;
	D2D1_RECT_F bounds;
	if (FAILED(ID2D1Factory_CreatePathGeometry(factory, &path)) || FAILED(ID2D1PathGeometry_Open(path, &sink)) ||
		FAILED(ID2D1Factory_CreateTransformedGeometry(factory, (ID2D1Geometry *)path, &twice, &moved)))
		return FALSE;
	member = (ID2D1Geometry *)moved;
	if (FAILED(ID2D1Factory_CreateGeometryGroup(factory, D2D1_FILL_MODE_WINDING, &member, 1, &group)))
		return FALSE;
	ID2D1GeometrySink_BeginFigure(sink, start, D2D1_FIGURE_BEGIN_FILLED);
	ID2D1GeometrySink_AddLines(sink, corners, 2);
	ID2D1GeometrySink_EndFigure(sink, D2D1_FIGURE_END_CLOSED);
	return SUCCEEDED(ID2D1GeometrySink_Close(sink)) && SUCCEEDED(ID2D1GeometryGroup_GetBounds(group, NULL, &bounds)) && bounds.left == 10 &&
		bounds.right == 26 && bounds.bottom == 8;
}

int raven_entry(void)
{
	static const D2D1_COLOR_F red = {1, 0, 0, 1}, half = {0, 1, 0, 0.5f};
	static const D2D1_GRADIENT_STOP stops[2] = {{0, {0, 0, 0, 0}}, {1, {0, 0, 0, 1}}};
	static const D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES across = {{0, 0}, {32, 0}};
	static const D2D1_RECT_F all = {0, 0, 64, 8}, inside = {0, 0, 4, 4};
	static const D2D1_MATRIX_3X2_F moved = {{{1, 0, 0, 1, 16, 0}}};
	static const UINT32 mask[4] = {0xff000000, 0x80000000, 0x40000000, 0}, colors[4] = {0xffff0000, 0xffff0000, 0xffff0000, 0xffff0000};
	const D2D1_RENDER_TARGET_PROPERTIES properties = {D2D1_RENDER_TARGET_TYPE_DEFAULT, {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, 96, 96};
	const D2D1_BITMAP_PROPERTIES format = {{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, 96, 96};
	const D2D1_SIZE_U four = {4, 1};
	const create_function create = (create_function)GetProcAddress(LoadLibraryW(L"d2d1.dll"), "D2D1CreateFactory");
	IWICImagingFactory *imaging;
	ID2D1Factory *factory;
	ID2D1SolidColorBrush *paint, *veil;
	ID2D1GradientStopCollection *collection;
	ID2D1LinearGradientBrush *gradient;
	ID2D1Bitmap *cover, *picture;
	ID2D1BitmapBrush *by_cover, *by_picture;
	ID2D1RectangleGeometry *shape;
	CoInitializeEx(NULL, COINIT_MULTITHREADED);
	if (!create || FAILED(create(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory, NULL, (void **)&factory)) ||
		FAILED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&imaging)) ||
		FAILED(IWICImagingFactory_CreateBitmap(imaging, 64, 8, &GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &pixels)) ||
		FAILED(ID2D1Factory_CreateWicBitmapRenderTarget(factory, pixels, &properties, &target)))
		return 1;
	if (FAILED(ID2D1RenderTarget_CreateSolidColorBrush(target, &red, NULL, &paint)) || FAILED(ID2D1RenderTarget_CreateSolidColorBrush(target, &half, NULL, &veil)) ||
		FAILED(target->lpVtbl->CreateGradientStopCollection(target, stops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &collection)) ||
		FAILED(ID2D1RenderTarget_CreateLinearGradientBrush(target, &across, NULL, collection, &gradient)) ||
		FAILED(ID2D1RenderTarget_CreateBitmap(target, four, mask, 16, &format, &cover)) ||
		FAILED(ID2D1RenderTarget_CreateBitmap(target, four, colors, 16, &format, &picture)) ||
		FAILED(target->lpVtbl->CreateBitmapBrush(target, cover, NULL, NULL, &by_cover)) ||
		FAILED(target->lpVtbl->CreateBitmapBrush(target, picture, NULL, NULL, &by_picture)) ||
		FAILED(ID2D1Factory_CreateRectangleGeometry(factory, &inside, &shape)))
		return 2;
	if (!follows_path(factory))
		return 7;
	if (!masks_meet(shape, (ID2D1Brush *)paint))
		return 8;
	if (!keeps_pixels(imaging, factory, &properties))
		return 9;
	/* The alpha of the brush, not its color, times the opacity of the layer. What is drawn after the layer is as it always is. */
	begin();
	push((ID2D1Brush *)veil, 0.5f);
	ID2D1RenderTarget_FillRectangle(target, &all, (ID2D1Brush *)paint);
	ID2D1RenderTarget_PopLayer(target);
	ID2D1RenderTarget_FillRectangle(target, &inside, (ID2D1Brush *)paint);
	if (ID2D1RenderTarget_EndDraw(target, NULL, NULL) || !near_to(alpha(40, 4), 64) || alpha(2, 2) != 255)
		return 3;
	/* A gradient pushed 16 to the right: clear up to there, half way at 32 and full from 48, whatever the transform is by the pop. */
	begin();
	ID2D1RenderTarget_SetTransform(target, &moved);
	push((ID2D1Brush *)gradient, 1);
	ID2D1RenderTarget_SetTransform(target, &still);
	ID2D1RenderTarget_FillRectangle(target, &all, (ID2D1Brush *)paint);
	ID2D1RenderTarget_PopLayer(target);
	if (ID2D1RenderTarget_EndDraw(target, NULL, NULL) || alpha(8, 4) || !near_to(alpha(32, 4), 130) || !near_to(alpha(56, 4), 255))
		return 4;
	begin();
	ID2D1RenderTarget_FillGeometry(target, (ID2D1Geometry *)shape, (ID2D1Brush *)by_picture, (ID2D1Brush *)by_cover);
	if (ID2D1RenderTarget_EndDraw(target, NULL, NULL) || alpha(0, 2) != 255 || !near_to(alpha(1, 2), 128) || !near_to(alpha(2, 2), 64) || alpha(3, 2) || alpha(6, 2))
		return 5;
	begin();
	ID2D1RenderTarget_FillGeometry(target, (ID2D1Geometry *)shape, (ID2D1Brush *)paint, (ID2D1Brush *)by_cover);
	return ID2D1RenderTarget_EndDraw(target, NULL, NULL) == (HRESULT)0x88990018 ? 0 : 6;
}
