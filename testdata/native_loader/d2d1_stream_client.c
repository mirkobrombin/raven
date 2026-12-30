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
