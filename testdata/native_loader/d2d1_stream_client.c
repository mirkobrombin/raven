// A command list told to a sink of the program's own, as printing and exporting do: what the sink draws again gives the pixels the list
// gives itself, and the calls it gets are the ones that were recorded. Returns 0, or the line of the check that failed.
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <d2d1_1.h>
#include <wincodec.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

enum { SIZE = 64 };

static ID2D1RenderTarget *target;
static ID2D1DeviceContext *context;
static IWICBitmap *pixels;
static UINT32 direct[SIZE * SIZE], streamed[SIZE * SIZE];
static int begun, ended, lines, rectangles, shapes, bitmaps, clips, layers;
static D2D1_RECT_F first;
static HRESULT refused;

typedef void *me;
#define SINK(name, ...) static HRESULT STDMETHODCALLTYPE sink_##name(__VA_ARGS__)

SINK(QueryInterface, me self, REFIID iid, void **out) { *out = NULL; return E_NOINTERFACE; }
static ULONG STDMETHODCALLTYPE sink_count(me self) { return 1; }
SINK(BeginDraw, me self) { ++begun; return S_OK; }
SINK(EndDraw, me self) { ++ended; return S_OK; }
SINK(SetAntialiasMode, me self, D2D1_ANTIALIAS_MODE mode) { ID2D1RenderTarget_SetAntialiasMode(target, mode); return S_OK; }
SINK(SetTags, me self, D2D1_TAG one, D2D1_TAG two) { return S_OK; }
SINK(SetTextAntialiasMode, me self, D2D1_TEXT_ANTIALIAS_MODE mode) { return S_OK; }
SINK(SetTextRenderingParams, me self, void *params) { return S_OK; }
SINK(SetTransform, me self, const D2D1_MATRIX_3X2_F *transform) { ID2D1RenderTarget_SetTransform(target, transform); return S_OK; }
SINK(SetPrimitiveBlend, me self, D2D1_PRIMITIVE_BLEND blend) { ID2D1DeviceContext_SetPrimitiveBlend(context, blend); return S_OK; }
SINK(SetUnitMode, me self, D2D1_UNIT_MODE mode) { return S_OK; }
SINK(Clear, me self, const D2D1_COLOR_F *color) { ID2D1RenderTarget_Clear(target, color); return S_OK; }
SINK(DrawGlyphRun, me self, D2D1_POINT_2F at, const void *run, const void *about, ID2D1Brush *brush, DWRITE_MEASURING_MODE mode) { return E_FAIL; }
SINK(DrawLine, me self, D2D1_POINT_2F from, D2D1_POINT_2F to, ID2D1Brush *brush, FLOAT width, ID2D1StrokeStyle *style)
{
	++lines;
	ID2D1RenderTarget_DrawLine(target, from, to, brush, width, style);
	return refused;
}
SINK(DrawGeometry, me self, ID2D1Geometry *shape, ID2D1Brush *brush, FLOAT width, ID2D1StrokeStyle *style)
{
	++shapes;
	ID2D1RenderTarget_DrawGeometry(target, shape, brush, width, style);
	return S_OK;
}
SINK(DrawRectangle, me self, const D2D1_RECT_F *rect, ID2D1Brush *brush, FLOAT width, ID2D1StrokeStyle *style)
{
	++rectangles;
	ID2D1RenderTarget_DrawRectangle(target, rect, brush, width, style);
	return S_OK;
}
SINK(DrawBitmap, me self, ID2D1Bitmap *bitmap, const D2D1_RECT_F *to, FLOAT opacity, D2D1_INTERPOLATION_MODE mode, const D2D1_RECT_F *from, const void *m)
{
	++bitmaps;
	ID2D1RenderTarget_DrawBitmap(target, bitmap, to, opacity, (D2D1_BITMAP_INTERPOLATION_MODE)mode, from);
	return S_OK;
}
SINK(DrawImage, me self, ID2D1Image *image, const D2D1_POINT_2F *at, const D2D1_RECT_F *part, D2D1_INTERPOLATION_MODE mode, D2D1_COMPOSITE_MODE how)
{
	ID2D1DeviceContext_DrawImage(context, image, at, part, mode, how);
	return S_OK;
}
SINK(DrawGdiMetafile, me self, void *metafile, const D2D1_POINT_2F *at) { return E_FAIL; }
SINK(FillMesh, me self, void *mesh, ID2D1Brush *brush) { return E_FAIL; }
SINK(FillOpacityMask, me self, ID2D1Bitmap *mask, ID2D1Brush *brush, const D2D1_RECT_F *to, const D2D1_RECT_F *from) { return E_FAIL; }
SINK(FillGeometry, me self, ID2D1Geometry *shape, ID2D1Brush *brush, ID2D1Brush *opacity)
{
	++shapes;
	ID2D1RenderTarget_FillGeometry(target, shape, brush, opacity);
	return S_OK;
}
SINK(FillRectangle, me self, const D2D1_RECT_F *rect, ID2D1Brush *brush)
{
	if (!rectangles++)
		first = *rect;
	ID2D1RenderTarget_FillRectangle(target, rect, brush);
	return S_OK;
}
SINK(PushAxisAlignedClip, me self, const D2D1_RECT_F *rect, D2D1_ANTIALIAS_MODE mode)
{
	++clips;
	ID2D1RenderTarget_PushAxisAlignedClip(target, rect, mode);
	return S_OK;
}
SINK(PushLayer, me self, const D2D1_LAYER_PARAMETERS1 *layer, ID2D1Layer *kept)
{
	++layers;
	ID2D1RenderTarget_PushLayer(target, (const D2D1_LAYER_PARAMETERS *)layer, kept);
	return S_OK;
}
SINK(PopAxisAlignedClip, me self) { ID2D1RenderTarget_PopAxisAlignedClip(target); return S_OK; }
SINK(PopLayer, me self) { ID2D1RenderTarget_PopLayer(target); return S_OK; }

static void *const methods[] = {sink_QueryInterface, sink_count, sink_count, sink_BeginDraw, sink_EndDraw, sink_SetAntialiasMode, sink_SetTags,
	sink_SetTextAntialiasMode, sink_SetTextRenderingParams, sink_SetTransform, sink_SetPrimitiveBlend, sink_SetUnitMode, sink_Clear, sink_DrawGlyphRun,
	sink_DrawLine, sink_DrawGeometry, sink_DrawRectangle, sink_DrawBitmap, sink_DrawImage, sink_DrawGdiMetafile, sink_FillMesh, sink_FillOpacityMask,
	sink_FillGeometry, sink_FillRectangle, sink_PushAxisAlignedClip, sink_PushLayer, sink_PopAxisAlignedClip, sink_PopLayer};
static void *const *const sink = methods;

static HRESULT stream(ID2D1CommandList *list)
{
	return ((HRESULT (STDMETHODCALLTYPE *)(void *, const void *))(*(void ***)list)[4])(list, &sink);
}

static const D2D1_MATRIX_3X2_F still = {{{1, 0, 0, 1, 0, 0}}}, moved = {{{1.5f, 0.25f, 0, 1, 6, 2}}};

/* Rectangles, a dashed line, an ellipse with a gradient, a bitmap, and all of it again in a clip and in a layer. */
static BOOL draw(ID2D1Factory *factory, ID2D1Bitmap *bitmap)
{
	static const D2D1_COLOR_F red = {1, 0, 0, 1}, blue = {0, 0, 1, 0.5f};
	static const D2D1_RECT_F square = {4, 4, 20, 12}, clip = {8, 20, 40, 60}, place = {24, 30, 40, 46};
	static const D2D1_GRADIENT_STOP colors[] = {{0, {0, 1, 0, 1}}, {1, {0, 0, 1, 1}}};
	static const D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES span = {{10, 20}, {40, 50}};
	static const D2D1_ELLIPSE ellipse = {{26, 36}, 14, 10};
	static const D2D1_POINT_2F from = {2, 50}, to = {60, 54};
	const D2D1_STROKE_STYLE_PROPERTIES dashed = {D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_LINE_JOIN_BEVEL, 4,
		D2D1_DASH_STYLE_DASH, 1};
	const D2D1_LAYER_PARAMETERS faint = {{0, 0, 64, 40}, NULL, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, still, 0.5f, NULL};
	ID2D1SolidColorBrush *paint, *glass;
	ID2D1GradientStopCollection *stops;
	ID2D1LinearGradientBrush *gradient;
	ID2D1StrokeStyle *style;
	if (FAILED(ID2D1RenderTarget_CreateSolidColorBrush(target, &red, NULL, &paint)) || FAILED(ID2D1RenderTarget_CreateSolidColorBrush(target, &blue, NULL, &glass)) ||
		FAILED(ID2D1RenderTarget_CreateGradientStopCollection(target, colors, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_MIRROR, &stops)) ||
		FAILED(ID2D1RenderTarget_CreateLinearGradientBrush(target, &span, NULL, stops, &gradient)) ||
		FAILED(ID2D1Factory_CreateStrokeStyle(factory, &dashed, NULL, 0, &style)))
		return FALSE;
	ID2D1RenderTarget_FillRectangle(target, &square, (ID2D1Brush *)paint);
	ID2D1RenderTarget_SetTransform(target, &moved);
	ID2D1RenderTarget_DrawRectangle(target, &square, (ID2D1Brush *)glass, 3, NULL);
	ID2D1RenderTarget_SetTransform(target, &still);
	ID2D1RenderTarget_DrawLine(target, from, to, (ID2D1Brush *)paint, 4, style);
	ID2D1RenderTarget_PushAxisAlignedClip(target, &clip, D2D1_ANTIALIAS_MODE_ALIASED);
	ID2D1RenderTarget_FillEllipse(target, &ellipse, (ID2D1Brush *)gradient);
	ID2D1RenderTarget_PushLayer(target, &faint, NULL);
	ID2D1RenderTarget_DrawBitmap(target, bitmap, &place, 0.75f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR, NULL);
	ID2D1RenderTarget_PopLayer(target);
	ID2D1RenderTarget_PopAxisAlignedClip(target);
	ID2D1StrokeStyle_Release(style);
	ID2D1LinearGradientBrush_Release(gradient);
	ID2D1GradientStopCollection_Release(stops);
	ID2D1SolidColorBrush_Release(glass);
	ID2D1SolidColorBrush_Release(paint);
	return TRUE;
}

int raven_entry(void)
{
	typedef HRESULT (WINAPI *create_function)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS *, void **);
	static const UINT32 checks[4] = {0xff102030, 0xffc0d0e0, 0xffc0d0e0, 0xff102030};
	static const D2D1_COLOR_F white = {1, 1, 1, 1};
	const create_function create = (create_function)GetProcAddress(LoadLibraryW(L"d2d1.dll"), "D2D1CreateFactory");
	const D2D1_PIXEL_FORMAT format = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
	const D2D1_RENDER_TARGET_PROPERTIES about = {D2D1_RENDER_TARGET_TYPE_DEFAULT, format, 96, 96, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT};
	const D2D1_BITMAP_PROPERTIES plain = {format, 96, 96};
	const D2D1_SIZE_U two = {2, 2};
	const WICRect whole = {0, 0, SIZE, SIZE};
	IWICImagingFactory *imaging;
	ID2D1Factory *factory;
	ID2D1Bitmap *bitmap;
	ID2D1CommandList *list;
	ID2D1Image *before;
	CHECK(SUCCEEDED(CoInitialize(NULL)));
	CHECK(create && SUCCEEDED(create(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory, NULL, (void **)&factory)));
	CHECK(SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&imaging)));
	CHECK(SUCCEEDED(IWICImagingFactory_CreateBitmap(imaging, SIZE, SIZE, &GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &pixels)));
	CHECK(SUCCEEDED(ID2D1Factory_CreateWicBitmapRenderTarget(factory, pixels, &about, &target)));
	CHECK(SUCCEEDED(ID2D1RenderTarget_QueryInterface(target, &IID_ID2D1DeviceContext, (void **)&context)));
	CHECK(SUCCEEDED(ID2D1RenderTarget_CreateBitmap(target, two, checks, 8, &plain, &bitmap)));
	CHECK(SUCCEEDED(ID2D1DeviceContext_CreateCommandList(context, &list)));
	ID2D1DeviceContext_GetTarget(context, &before);
	ID2D1RenderTarget_BeginDraw(target);
	ID2D1DeviceContext_SetTarget(context, (ID2D1Image *)list);
	CHECK(draw(factory, bitmap));
	CHECK(stream(list) == D2DERR_WRONG_STATE && !begun);
	CHECK(SUCCEEDED(((HRESULT (STDMETHODCALLTYPE *)(void *))(*(void ***)list)[5])(list)));
	ID2D1DeviceContext_SetTarget(context, before);
	ID2D1RenderTarget_Clear(target, &white);
	ID2D1DeviceContext_DrawImage(context, (ID2D1Image *)list, NULL, NULL, D2D1_INTERPOLATION_MODE_LINEAR, D2D1_COMPOSITE_MODE_SOURCE_OVER);
	CHECK(SUCCEEDED(ID2D1RenderTarget_EndDraw(target, NULL, NULL)));
	CHECK(SUCCEEDED(IWICBitmap_CopyPixels(pixels, &whole, SIZE * 4, sizeof direct, (BYTE *)direct)));
	ID2D1RenderTarget_BeginDraw(target);
	ID2D1RenderTarget_Clear(target, &white);
	CHECK(stream(list) == S_OK);
	CHECK(SUCCEEDED(ID2D1RenderTarget_EndDraw(target, NULL, NULL)));
	CHECK(SUCCEEDED(IWICBitmap_CopyPixels(pixels, &whole, SIZE * 4, sizeof streamed, (BYTE *)streamed)));
	CHECK(begun == 1 && ended == 1 && lines == 1 && rectangles == 2 && shapes == 1 && bitmaps == 1 && clips == 1 && layers == 1);
	CHECK(first.left == 4 && first.top == 4 && first.right == 20 && first.bottom == 12);
	/* The list blends its colors on nothing and then on the white, the sink on the white at once: they may differ by a rounding. */
	CHECK((direct[8 * SIZE + 8] & 0xffffff) != 0xffffff && (direct[36 * SIZE + 20] & 0xffffff) != 0xffffff);
	for (int index = 0; index < SIZE * SIZE * 4; ++index) {
		const int apart = ((BYTE *)direct)[index] - ((BYTE *)streamed)[index];
		CHECK(apart >= -3 && apart <= 3);
	}
	/* A sink that fails ends the streaming with its error. */
	refused = E_ABORT;
	ID2D1RenderTarget_BeginDraw(target);
	CHECK(stream(list) == E_ABORT && ended == 1 && clips == 1 && begun == 2);
	ID2D1RenderTarget_EndDraw(target, NULL, NULL);
	return 0;
}
