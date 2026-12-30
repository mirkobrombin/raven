/* The effects Direct2D itself provides: what each covers and the pixels it makes. The numbers of the blurs are those Direct2D gives for
   its default quality. The exit code names the first check that failed. */
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <d2d1_1.h>
#include <d2d1effects.h>
#include <wincodec.h>

typedef HRESULT (WINAPI *create_function)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS *, void **);
typedef HRESULT (STDMETHODCALLTYPE *set_value)(void *, UINT32, D2D1_PROPERTY_TYPE, const BYTE *, UINT32);
typedef void (STDMETHODCALLTYPE *set_input)(void *, UINT32, ID2D1Image *, BOOL);
typedef void (STDMETHODCALLTYPE *get_output)(void *, ID2D1Image **);

static IWICBitmap *pixels;
static ID2D1RenderTarget *target;
static ID2D1DeviceContext *context;
static ID2D1Bitmap *red, *green;

static ID2D1Effect *effect_on(REFCLSID clsid, ID2D1Bitmap *first, ID2D1Bitmap *second)
{
	ID2D1Effect *effect = NULL;
	if (FAILED(ID2D1DeviceContext_CreateEffect(context, clsid, &effect)))
		return NULL;
	((set_input)(*(void ***)effect)[14])(effect, 0, (ID2D1Image *)first, TRUE);
	if (second)
		((set_input)(*(void ***)effect)[14])(effect, 1, (ID2D1Image *)second, TRUE);
	return effect;
}

static BOOL set(ID2D1Effect *effect, UINT32 index, const void *value, UINT32 size)
{
	return SUCCEEDED(((set_value)(*(void ***)effect)[9])(effect, index, D2D1_PROPERTY_TYPE_UNKNOWN, value, size));
}

/* Whether an effect covers a rectangle. */
static BOOL covers(ID2D1Effect *effect, float left, float top, float right, float bottom)
{
	D2D1_RECT_F bounds = {0, 0, 0, 0};
	ID2D1Image *image = NULL;
	HRESULT result;
	((get_output)(*(void ***)effect)[18])(effect, &image);
	result = ID2D1DeviceContext_GetImageLocalBounds(context, image, &bounds);
	IUnknown_Release((IUnknown *)image);
	return SUCCEEDED(result) && bounds.left == left && bounds.top == top && bounds.right == right && bounds.bottom == bottom;
}

/* Draws an effect with the image's corner at 16, 16 and tells whether a pixel of the image is a color, as red, green, blue and alpha. */
static BOOL shows(ID2D1Effect *effect, int x, int y, UINT32 wanted)
{
	static const D2D1_COLOR_F clear;
	static const D2D1_POINT_2F corner = {16, 16};
	const WICRect one = {x + 16, y + 16, 1, 1};
	ID2D1Image *image = NULL;
	BYTE bgra[4] = {0};
	int channel;
	((get_output)(*(void ***)effect)[18])(effect, &image);
	ID2D1RenderTarget_BeginDraw(target);
	ID2D1RenderTarget_Clear(target, &clear);
	ID2D1DeviceContext_DrawImage(context, image, &corner, NULL, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, D2D1_COMPOSITE_MODE_SOURCE_OVER);
	IUnknown_Release((IUnknown *)image);
	if (FAILED(ID2D1RenderTarget_EndDraw(target, NULL, NULL)) || FAILED(IWICBitmap_CopyPixels(pixels, &one, 4, 4, bgra)))
		return FALSE;
	for (channel = 0; channel < 4; ++channel) {
		const int have = bgra[channel == 3 ? 3 : 2 - channel], want = (wanted >> (24 - channel * 8)) & 0xff;
		if (have < want - 3 || have > want + 3)
			return FALSE;
	}
	return TRUE;
}

static int check_blurs(void)
{
	static const D2D1_VECTOR_4F blue = {0, 0, 1, 1};
	const float small = 0.2f, large = 10;
	ID2D1Effect *shadow = effect_on(&CLSID_D2D1Shadow, red, NULL), *blur = effect_on(&CLSID_D2D1GaussianBlur, red, NULL);
	/* The image is 40 by 30. Three is the deviation both start with. */
	if (!shadow || !blur || !covers(shadow, -11, -11, 50, 41) || !covers(blur, -11, -11, 50, 41))
		return 10;
	if (!set(shadow, D2D1_SHADOW_PROP_COLOR, &blue, sizeof(blue)) || !shows(shadow, 20, 15, 0x0000ffff) || !shows(shadow, -14, 15, 0) ||
		shows(shadow, -1, 15, 0))
		return 11;
	if (!set(blur, D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, &small, sizeof(small)) || !covers(blur, -1, -1, 41, 31) ||
		!set(blur, D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, &large, sizeof(large)) || !covers(blur, -31, -31, 69, 61))
		return 12;
	return 0;
}

static int check_placing(void)
{
	static const D2D1_MATRIX_3X2_F moved = {{{1, 0, 0, 1, 3, 2}}}, twice = {{{2, 0, 0, 2, 0, 0}}};
	static const D2D1_VECTOR_4F part = {4, 4, 12, 10};
	const D2D1_POINT_2F half = {0.5f, 0.5f};
	const UINT32 wide = 5, dilate = D2D1_MORPHOLOGY_MODE_DILATE;
	ID2D1Effect *affine = effect_on(&CLSID_D2D12DAffineTransform, red, NULL), *scale = effect_on(&CLSID_D2D1Scale, red, NULL);
	ID2D1Effect *crop = effect_on(&CLSID_D2D1Crop, red, NULL), *grown = effect_on(&CLSID_D2D1Morphology, red, NULL);
	ID2D1Effect *border = effect_on(&CLSID_D2D1Border, red, NULL);
	/* A move by whole pixels covers just that; anything else half a pixel more, before it is transformed. */
	if (!affine || !covers(affine, 0, 0, 40, 30) || !set(affine, D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX, &moved, sizeof(moved)) ||
		!covers(affine, 3, 2, 43, 32) || !shows(affine, 3, 2, 0xff0000ff) || !shows(affine, 2, 2, 0))
		return 20;
	if (!set(affine, D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX, &twice, sizeof(twice)) || !covers(affine, -1, -1, 81, 61) ||
		!shows(affine, 60, 40, 0xff0000ff))
		return 21;
	if (!scale || !set(scale, 0, &half, sizeof(half)) || !shows(scale, 10, 10, 0xff0000ff) || !shows(scale, 22, 10, 0))
		return 22;
	if (!crop || !set(crop, D2D1_CROP_PROP_RECT, &part, sizeof(part)) || !covers(crop, 4, 4, 12, 10) || !shows(crop, 5, 5, 0xff0000ff) || !shows(crop, 2, 5, 0))
		return 23;
	if (!grown || !set(grown, D2D1_MORPHOLOGY_PROP_MODE, &dilate, sizeof(dilate)) || !set(grown, D2D1_MORPHOLOGY_PROP_WIDTH, &wide, sizeof(wide)) ||
		!covers(grown, -2, 0, 42, 30) || !shows(grown, -2, 5, 0xff0000ff))
		return 24;
	return border && shows(border, 60, 40, 0xff0000ff) && shows(border, -10, -10, 0xff0000ff) ? 0 : 25;
}

/* The green image is half clear. In an effect of two images the first lies below. */
static int check_colors(void)
{
	static const struct { UINT32 mode, wanted; } composites[] = {{D2D1_COMPOSITE_MODE_SOURCE_OVER, 0x7f8000ff}, {D2D1_COMPOSITE_MODE_SOURCE_IN, 0x00800080},
		{D2D1_COMPOSITE_MODE_DESTINATION_OUT, 0x7f00007f}, {D2D1_COMPOSITE_MODE_XOR, 0x7f00007f}, {D2D1_COMPOSITE_MODE_SOURCE_COPY, 0x00800080}},
		blends[] = {{D2D1_BLEND_MODE_MULTIPLY, 0x7f0000ff}, {D2D1_BLEND_MODE_SCREEN, 0xff8000ff}, {D2D1_BLEND_MODE_DIFFERENCE, 0xff8000ff},
		{D2D1_BLEND_MODE_DARKEN, 0x7f0000ff}, {D2D1_BLEND_MODE_LINEAR_DODGE, 0xff8000ff}};
	static const float ramp[2] = {1, 0};
	const float none = 0, turn = 120;
	ID2D1Effect *composite = effect_on(&CLSID_D2D1Composite, red, green), *blend = effect_on(&CLSID_D2D1Blend, red, green);
	ID2D1Effect *gray = effect_on(&CLSID_D2D1Saturation, red, NULL), *hue = effect_on(&CLSID_D2D1HueRotation, red, NULL);
	ID2D1Effect *table = effect_on(&CLSID_D2D1TableTransfer, red, NULL);
	UINT32 index;
	for (index = 0; index < ARRAYSIZE(composites); ++index)
		if (!composite || !set(composite, D2D1_COMPOSITE_PROP_MODE, &composites[index].mode, 4) || !shows(composite, 5, 5, composites[index].wanted))
			return 30 + (int)index;
	for (index = 0; index < ARRAYSIZE(blends); ++index)
		if (!blend || !set(blend, D2D1_BLEND_PROP_MODE, &blends[index].mode, 4) || !shows(blend, 5, 5, blends[index].wanted))
			return 40 + (int)index;
	if (!gray || !set(gray, 0, &none, sizeof(none)) || !shows(gray, 5, 5, 0x363636ff))
		return 50;
	if (!hue || !set(hue, 0, &turn, sizeof(turn)) || !shows(hue, 5, 5, 0x007100ff))
		return 51;
	return table && set(table, D2D1_TABLETRANSFER_PROP_RED_TABLE, ramp, sizeof(ramp)) && shows(table, 5, 5, 0x000000ff) ? 0 : 52;
}

/* The color, as red, green, blue and alpha, of a pixel of the target. */
static UINT32 color_at(int x, int y)
{
	const WICRect one = {x, y, 1, 1};
	BYTE bgra[4] = {0};
	IWICBitmap_CopyPixels(pixels, &one, 4, 4, bgra);
	return (UINT32)bgra[2] << 24 | (UINT32)bgra[1] << 16 | (UINT32)bgra[0] << 8 | bgra[3];
}

/* The blend of primitives set on a context, and the composite mode an image is drawn with. */
static int check_blends(void)
{
	static const struct { D2D1_PRIMITIVE_BLEND blend; UINT32 wanted; } blends[] = {{D2D1_PRIMITIVE_BLEND_COPY, 0x00800080},
		{D2D1_PRIMITIVE_BLEND_MIN, 0x00000080}, {D2D1_PRIMITIVE_BLEND_ADD, 0xff8000ff}, {(D2D1_PRIMITIVE_BLEND)4, 0xff8000ff}};
	static const D2D1_COLOR_F ground = {1, 0, 0, 1};
	static const D2D1_POINT_2F corner = {8, 8};
	static const D2D1_RECT_F place = {8, 8, 48, 38};
	UINT32 index;
	for (index = 0; index < ARRAYSIZE(blends); ++index) {
		ID2D1RenderTarget_BeginDraw(target);
		ID2D1RenderTarget_Clear(target, &ground);
		ID2D1DeviceContext_SetPrimitiveBlend(context, blends[index].blend);
		ID2D1RenderTarget_DrawBitmap(target, green, &place, 1, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR, NULL);
		ID2D1DeviceContext_SetPrimitiveBlend(context, D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
		if (ID2D1RenderTarget_EndDraw(target, NULL, NULL) || color_at(20, 20) != blends[index].wanted || color_at(2, 2) != 0xff0000ff)
			return 60 + (int)index;
	}
	/* A copy leaves nothing outside the image, a bounded one what was there. */
	for (index = D2D1_COMPOSITE_MODE_SOURCE_COPY; index <= D2D1_COMPOSITE_MODE_BOUNDED_SOURCE_COPY; ++index) {
		ID2D1RenderTarget_BeginDraw(target);
		ID2D1RenderTarget_Clear(target, &ground);
		ID2D1DeviceContext_DrawImage(context, (ID2D1Image *)green, &corner, NULL, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, (D2D1_COMPOSITE_MODE)index);
		if (ID2D1RenderTarget_EndDraw(target, NULL, NULL) || color_at(20, 20) != 0x00800080 ||
			color_at(2, 2) != (index == D2D1_COMPOSITE_MODE_SOURCE_COPY ? 0 : 0xff0000ff))
			return 64;
	}
	return 0;
}

int raven_entry(void)
{
	static UINT32 reds[40 * 30], greens[40 * 30];
	const D2D1_RENDER_TARGET_PROPERTIES properties = {D2D1_RENDER_TARGET_TYPE_DEFAULT, {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, 96, 96};
	const D2D1_BITMAP_PROPERTIES format = {{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, 96, 96};
	const D2D1_SIZE_U size = {40, 30};
	const create_function create = (create_function)GetProcAddress(LoadLibraryW(L"d2d1.dll"), "D2D1CreateFactory");
	IWICImagingFactory *imaging;
	ID2D1Factory *factory;
	int index, failed;
	for (index = 0; index < 40 * 30; ++index) {
		reds[index] = 0xffff0000;
		greens[index] = 0x80008000;
	}
	CoInitializeEx(NULL, COINIT_MULTITHREADED);
	if (!create || FAILED(create(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory, NULL, (void **)&factory)) ||
		FAILED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&imaging)) ||
		FAILED(IWICImagingFactory_CreateBitmap(imaging, 128, 96, &GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &pixels)) ||
		FAILED(ID2D1Factory_CreateWicBitmapRenderTarget(factory, pixels, &properties, &target)) ||
		FAILED(ID2D1RenderTarget_QueryInterface(target, &IID_ID2D1DeviceContext, (void **)&context)) ||
		FAILED(ID2D1RenderTarget_CreateBitmap(target, size, reds, 160, &format, &red)) ||
		FAILED(ID2D1RenderTarget_CreateBitmap(target, size, greens, 160, &format, &green)))
		return 1;
	failed = check_blurs();
	if (!failed)
		failed = check_placing();
	if (!failed)
		failed = check_blends();
	return failed ? failed : check_colors();
}
