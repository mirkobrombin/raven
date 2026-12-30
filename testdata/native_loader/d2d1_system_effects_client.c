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

static int check_blurs(void)
{
	const float small = 0.2f, large = 10;
	ID2D1Effect *shadow = effect_on(&CLSID_D2D1Shadow, red, NULL), *blur = effect_on(&CLSID_D2D1GaussianBlur, red, NULL);
	/* The image is 40 by 30. Three is the deviation both start with. */
	if (!shadow || !blur || !covers(shadow, -11, -11, 50, 41) || !covers(blur, -11, -11, 50, 41))
		return 10;
	if (!set(blur, D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, &small, sizeof(small)) || !covers(blur, -1, -1, 41, 31) ||
		!set(blur, D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, &large, sizeof(large)) || !covers(blur, -31, -31, 69, 61))
		return 12;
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
	return failed;
}
