// The visual interface Windows does not document that the Windows App SDK sizes visuals through: two methods set the size along each
// axis, two the part of the parent's size added when drawn. A 40 by 40 parent so sized holds a red child of no size of its own and half
// its parent's, which covers 20 by 20 pixels. One more method hands the visual the number of the sink its input goes to, a value
// and not an object. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <winstring.h>
#include <activation.h>
#include <windows.ui.composition.h>
#include "../../native/guest/raven-composition/composition_interfaces.h"

typedef HRESULT (WINAPI *activate_function)(HSTRING, IInspectable **);
typedef HRESULT (WINAPI *reference_function)(PCWSTR, UINT32, HSTRING_HEADER *, HSTRING *);
typedef struct { const struct ICompositorControllerVtbl *lpVtbl; } controller_object;
typedef struct { const struct ICompositorDesktopInteropVtbl *lpVtbl; } desktop_object;
typedef HRESULT (STDMETHODCALLTYPE *float_method)(void *, float);
typedef HRESULT (STDMETHODCALLTYPE *input_method)(void *, UINT64);

static const GUID IID_visual_sizes = {0x2c4eef28, 0x1bc0, 0x4736, {0xb7, 0xdd, 0xb6, 0x26, 0x92, 0xf9, 0xbd, 0x67}};
/* The interface's places: the sink of the input, the size along each axis, then the size relative to the parent's along each axis. */
enum { INPUT_SINK = 35, SIZE_X = 36, SIZE_Y = 37, RELATIVE_X = 40, RELATIVE_Y = 41 };

static BOOL set_input(void *visual, UINT64 sink)
{
	void *face = NULL;
	if (FAILED(IUnknown_QueryInterface((IUnknown *)visual, &IID_visual_sizes, &face)))
		return FALSE;
	const HRESULT result = ((input_method)(*(void ***)face)[INPUT_SINK])(face, sink);
	IUnknown_Release((IUnknown *)face);
	return result == S_OK;
}

static BOOL set(void *visual, int place, float value)
{
	void *face = NULL;
	if (FAILED(IUnknown_QueryInterface((IUnknown *)visual, &IID_visual_sizes, &face)))
		return FALSE;
	const HRESULT result = ((float_method)(*(void ***)face)[place])(face, value);
	IUnknown_Release((IUnknown *)face);
	return result == S_OK;
}

#define CLOSE(value, wanted) ((value) - (wanted) <= 2 && (wanted) - (value) <= 2)
static BOOL matches(COLORREF value, int red, int green, int blue)
{
	return CLOSE(GetRValue(value), red) && CLOSE(GetGValue(value), green) && CLOSE(GetBValue(value), blue);
}

int raven_entry(void)
{
	static const WCHAR name[] = L"Windows.UI.Composition.Core.CompositorController";
	HMODULE runtime = LoadLibraryW(L"combase.dll");
	activate_function activate = (activate_function)GetProcAddress(runtime, "RoActivateInstance");
	reference_function reference = (reference_function)GetProcAddress(runtime, "WindowsCreateStringReference");
	HSTRING_HEADER header; HSTRING class_name;
	IInspectable *object = NULL, *desktop_target = NULL;
	controller_object *controller = NULL; desktop_object *desktop = NULL;
	__x_ABI_CWindows_CUI_CComposition_CICompositor *compositor = NULL;
	if (!activate || !reference || FAILED(reference(name, ARRAYSIZE(name) - 1, &header, &class_name)) || activate(class_name, &object) != S_OK ||
		FAILED(IInspectable_QueryInterface(object, &IID_ICompositorController, (void **)&controller)) ||
		FAILED(controller->lpVtbl->get_Compositor(controller, (void **)&compositor)) ||
		FAILED(compositor->lpVtbl->QueryInterface(compositor, &IID_ICompositorDesktopInterop, (void **)&desktop)))
		return 1;
	WNDCLASSW type = {0, DefWindowProcW, 0, 0, GetModuleHandleW(NULL), NULL, NULL, GetStockObject(WHITE_BRUSH), NULL, L"VisualSizes"};
	HWND window = RegisterClassW(&type) ? CreateWindowExW(0, type.lpszClassName, L"sizes", WS_POPUP | WS_VISIBLE, 40, 40, 64, 64, NULL, NULL, NULL, NULL) : NULL;
	__x_ABI_CWindows_CUI_CComposition_CICompositionTarget *target = NULL;
	if (!window || (UpdateWindow(window), FAILED(desktop->lpVtbl->CreateDesktopWindowTarget(desktop, window, FALSE, (void **)&desktop_target))) ||
		FAILED(IInspectable_QueryInterface(desktop_target, &IID___x_ABI_CWindows_CUI_CComposition_CICompositionTarget, (void **)&target)))
		return 2;
	__x_ABI_CWindows_CUI_CComposition_CIContainerVisual *parent = NULL;
	__x_ABI_CWindows_CUI_CComposition_CIVisual *parent_visual = NULL, *child_visual = NULL;
	__x_ABI_CWindows_CUI_CComposition_CIVisualCollection *children = NULL;
	__x_ABI_CWindows_CUI_CComposition_CISpriteVisual *child = NULL;
	__x_ABI_CWindows_CUI_CComposition_CICompositionColorBrush *color = NULL; __x_ABI_CWindows_CUI_CComposition_CICompositionBrush *brush = NULL;
	__x_ABI_CWindows_CUI_CColor red = {255, 255, 0, 0};
	if (FAILED(compositor->lpVtbl->CreateContainerVisual(compositor, &parent)) || FAILED(parent->lpVtbl->get_Children(parent, &children)) ||
		FAILED(parent->lpVtbl->QueryInterface(parent, &IID___x_ABI_CWindows_CUI_CComposition_CIVisual, (void **)&parent_visual)) ||
		FAILED(compositor->lpVtbl->CreateSpriteVisual(compositor, &child)) || FAILED(compositor->lpVtbl->CreateColorBrushWithColor(compositor, red, &color)) ||
		FAILED(color->lpVtbl->QueryInterface(color, &IID___x_ABI_CWindows_CUI_CComposition_CICompositionBrush, (void **)&brush)) ||
		FAILED(child->lpVtbl->put_Brush(child, brush)) ||
		FAILED(child->lpVtbl->QueryInterface(child, &IID___x_ABI_CWindows_CUI_CComposition_CIVisual, (void **)&child_visual)))
		return 3;
	__x_ABI_CWindows_CFoundation_CNumerics_CVector2 size = {0};
	if (!set(parent_visual, SIZE_X, 40) || !set(parent_visual, SIZE_Y, 40) || FAILED(parent_visual->lpVtbl->get_Size(parent_visual, &size)) ||
		size.X != 40 || size.Y != 40)
		return 4;
	if (!set(child_visual, RELATIVE_X, 0.5f) || !set(child_visual, RELATIVE_Y, 0.5f) || FAILED(child_visual->lpVtbl->get_Size(child_visual, &size)) ||
		size.X != 0 || size.Y != 0)
		return 5;
	if (!set_input(child_visual, 0x474) || !set_input(child_visual, 0))
		return 9;
	if (FAILED(children->lpVtbl->InsertAtTop(children, child_visual)) || FAILED(target->lpVtbl->put_Root(target, parent_visual)) ||
		FAILED(controller->lpVtbl->Commit(controller)))
		return 6;
	HDC dc = GetDC(window);
	const BOOL inside = matches(GetPixel(dc, 10, 10), 255, 0, 0) && matches(GetPixel(dc, 18, 18), 255, 0, 0);
	const BOOL outside = matches(GetPixel(dc, 22, 22), 255, 255, 255) && matches(GetPixel(dc, 30, 5), 255, 255, 255);
	ReleaseDC(window, dc);
	return !inside ? 7 : !outside ? 8 : 0;
}
