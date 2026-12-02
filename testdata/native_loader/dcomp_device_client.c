// DirectComposition's device as desktop programs use it: a device made without a rendering device, its desktop, device and device 2
// faces, a target for a window, visuals placed and nested, the tree committed, and every object released. The exit code names the
// first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static const GUID iid_desktop = {0x5f4633fe, 0x1e08, 0x4cb8, {0x8c, 0x75, 0xce, 0x24, 0x33, 0x3f, 0x56, 0x02}};
static const GUID iid_device = {0xc37ea93a, 0xe7aa, 0x450d, {0xb1, 0x6f, 0x97, 0x46, 0xcb, 0x04, 0x07, 0xf3}};
static const GUID iid_device2 = {0x75f6468d, 0x1b8e, 0x447c, {0x9b, 0xc6, 0x75, 0xfe, 0xa8, 0x0b, 0x5b, 0x25}};
static const GUID iid_visual = {0x4d93059d, 0x097b, 0x4651, {0x9a, 0x60, 0xf0, 0xf2, 0x51, 0x16, 0xe2, 0xf3}};
static const GUID iid_visual2 = {0xe8de1639, 0x4331, 0x4b26, {0xbc, 0x5f, 0x6a, 0x32, 0x1d, 0x34, 0x7a, 0x85}};

typedef struct object {
	void **vtbl;
} object;

typedef struct {
	LARGE_INTEGER last_frame;
	UINT rate_numerator, rate_denominator;
	LARGE_INTEGER now, frequency, next_frame;
} frame_statistics;

typedef HRESULT (WINAPI *create_device)(void *, const GUID *, void **);
typedef HRESULT (WINAPI *query_method)(object *, const GUID *, object **);
typedef ULONG (WINAPI *release_method)(object *);
typedef HRESULT (WINAPI *plain_method)(object *);
typedef HRESULT (WINAPI *statistics_method)(object *, frame_statistics *);
typedef HRESULT (WINAPI *target_method)(object *, HWND, BOOL, object **);
typedef HRESULT (WINAPI *make_method)(object *, object **);
typedef HRESULT (WINAPI *offset_method)(object *, float);
typedef HRESULT (WINAPI *add_method)(object *, object *, BOOL, object *);
typedef HRESULT (WINAPI *child_method)(object *, object *);
typedef HRESULT (WINAPI *state_method)(object *, BOOL *);

static HRESULT query(object *self, const GUID *iid, object **out) { return ((query_method)self->vtbl[0])(self, iid, out); }
static ULONG release(object *self) { return ((release_method)self->vtbl[2])(self); }
static HRESULT call(object *self, int slot) { return ((plain_method)self->vtbl[slot])(self); }

int raven_entry(void)
{
	HMODULE library = LoadLibraryW(L"dcomp.dll");
	if (!library)
		return 1;
	create_device create = (create_device)GetProcAddress(library, "DCompositionCreateDevice2");
	if (!create || !GetProcAddress(library, "DCompositionCreateDevice3") || !GetProcAddress(library, "DCompositionCreateDevice"))
		return 2;
	object *desktop = NULL, *device = NULL, *device2 = NULL, *missing = (object *)1;
	if (create(NULL, &iid_desktop, (void **)&desktop) != S_OK || !desktop)
		return 3;
	if (query(desktop, &iid_device, &device) != S_OK || query(desktop, &iid_device2, &device2) != S_OK)
		return 4;
	if (query(desktop, &iid_visual, &missing) != E_NOINTERFACE || missing)
		return 5;
	frame_statistics statistics = {0};
	if (((statistics_method)desktop->vtbl[5])(desktop, &statistics) != S_OK || !statistics.frequency.QuadPart ||
		!statistics.rate_numerator || !statistics.rate_denominator || statistics.next_frame.QuadPart <= statistics.last_frame.QuadPart)
		return 6;
	WNDCLASSW type = {0};
	type.lpfnWndProc = DefWindowProcW;
	type.hInstance = GetModuleHandleW(NULL);
	type.lpszClassName = L"RavenDCompDevice";
	RegisterClassW(&type);
	HWND window = CreateWindowExW(0, type.lpszClassName, L"dcomp", WS_OVERLAPPEDWINDOW, 0, 0, 200, 150, NULL, NULL, type.hInstance, NULL);
	if (!window)
		return 7;
	object *target = NULL, *again = NULL;
	if (((target_method)desktop->vtbl[24])(desktop, window, TRUE, &target) != S_OK || !target)
		return 8;
	// A window shows one tree: a second target for it fails with DCOMPOSITION_ERROR_WINDOW_ALREADY_COMPOSED.
	if (((target_method)desktop->vtbl[24])(desktop, window, TRUE, &again) != (HRESULT)0x88980800 || again)
		return 9;
	object *root = NULL, *child = NULL, *root2 = NULL;
	if (((make_method)desktop->vtbl[6])(desktop, &root) != S_OK || ((make_method)device->vtbl[7])(device, &child) != S_OK)
		return 10;
	if (query(root, &iid_visual2, &root2) != S_OK || ((offset_method)root->vtbl[4])(root, 10.5f) != S_OK ||
		((offset_method)root->vtbl[6])(root, 4.0f) != S_OK)
		return 11;
	if (((add_method)root->vtbl[16])(root, child, FALSE, NULL) != S_OK)
		return 12;
	// A visual has one parent at a time.
	if (((add_method)root->vtbl[16])(root, child, FALSE, NULL) != E_INVALIDARG)
		return 13;
	if (((child_method)root->vtbl[17])(root, child) != S_OK || ((add_method)root->vtbl[16])(root, child, TRUE, NULL) != S_OK)
		return 14;
	if (((child_method)target->vtbl[3])(target, root) != S_OK)
		return 15;
	if (call(desktop, 3) != S_OK || call(device2, 4) != S_OK)
		return 16;
	BOOL valid = FALSE;
	if (((state_method)device->vtbl[27])(device, &valid) != S_OK || !valid)
		return 17;
	if (((child_method)target->vtbl[3])(target, NULL) != S_OK || call(root, 18) != S_OK || call(desktop, 3) != S_OK)
		return 18;
	release(child);
	release(root2);
	release(root);
	release(target);
	release(device);
	release(device2);
	if (release(desktop) != 0)
		return 19;
	DestroyWindow(window);
	return 0;
}
