// Windows.ApplicationModel.DataTransfer.DragDrop.Core.CoreDragDropManager for a desktop window, as the Windows App SDK's input takes
// it: IDragDropManagerInterop::GetForWindow gives the window's manager, the same one each time, which keeps TargetRequested handlers and
// whether operations may run at once; a handle that is no window is refused. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <roapi.h>
#include <winstring.h>

typedef struct object object;
struct object {
	void **table;
};

typedef ULONG (WINAPI *release_method)(object *);
typedef HRESULT (WINAPI *for_window_method)(object *, HWND, const GUID *, object **);
typedef HRESULT (WINAPI *add_method)(object *, object *, INT64 *);
typedef HRESULT (WINAPI *remove_method)(object *, INT64);
typedef HRESULT (WINAPI *get_flag_method)(object *, BOOLEAN *);
typedef HRESULT (WINAPI *put_flag_method)(object *, BOOLEAN);

static const GUID interop_iid = {0x5ad8cba7, 0x4c01, 0x4dac, {0x90, 0x74, 0x82, 0x78, 0x94, 0x29, 0x2d, 0x63}};
static const GUID manager_iid = {0x7d56d344, 0x8464, 0x4faf, {0xaa, 0x49, 0x37, 0xea, 0x6e, 0x2d, 0x7b, 0xd1}};

/* A handler that is never called: it only has to count its references. */
static LONG handler_refs = 1;
static HRESULT WINAPI handler_query(object *self, const GUID *iid, void **out) { *out = self; InterlockedIncrement(&handler_refs); return S_OK; }
static ULONG WINAPI handler_reference(object *self) { return InterlockedIncrement(&handler_refs); }
static ULONG WINAPI handler_release(object *self) { return InterlockedDecrement(&handler_refs); }
static HRESULT WINAPI handler_invoke(object *self, object *sender, object *arguments) { return S_OK; }
static void *handler_table[] = {handler_query, handler_reference, handler_release, handler_invoke};
static object handler = {handler_table};

int raven_entry(void)
{
	if (FAILED(RoInitialize(RO_INIT_SINGLETHREADED)))
		return 1;
	static const WCHAR name[] = L"Windows.ApplicationModel.DataTransfer.DragDrop.Core.CoreDragDropManager";
	HSTRING_HEADER header;
	HSTRING class_name = NULL;
	object *interop = NULL, *manager = NULL, *again = NULL, *none = (object *)1;
	if (WindowsCreateStringReference(name, ARRAYSIZE(name) - 1, &header, &class_name) != S_OK ||
		RoGetActivationFactory(class_name, &interop_iid, (void **)&interop) != S_OK)
		return 2;
	HWND window = CreateWindowExW(0, L"STATIC", L"drop", WS_OVERLAPPEDWINDOW, 0, 0, 200, 100, NULL, NULL, NULL, NULL);
	if (!window)
		return 3;
	for_window_method for_window = (for_window_method)interop->table[6];
	if (for_window(interop, window, &manager_iid, &manager) != S_OK || !manager)
		return 4;
	if (for_window(interop, window, &manager_iid, &again) != S_OK || again != manager)
		return 5;
	((release_method)again->table[2])(again);
	INT64 token = 0;
	if (((add_method)manager->table[6])(manager, &handler, &token) != S_OK || !token || handler_refs < 2)
		return 6;
	if (((remove_method)manager->table[7])(manager, token) != S_OK || handler_refs != 1)
		return 7;
	BOOLEAN concurrent = FALSE;
	if (((put_flag_method)manager->table[9])(manager, TRUE) != S_OK || ((get_flag_method)manager->table[8])(manager, &concurrent) != S_OK ||
		!concurrent)
		return 8;
	if (for_window(interop, (HWND)(ULONG_PTR)0x1234, &manager_iid, &none) != E_INVALIDARG || none)
		return 9;
	((release_method)manager->table[2])(manager);
	((release_method)interop->table[2])(interop);
	DestroyWindow(window);
	RoUninitialize();
	return 0;
}
