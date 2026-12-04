// A UWP XAML app as Visual Studio's blank template writes one, in C: Application.Start's callback composes the app over
// Windows.UI.Xaml.Application, whose OnLaunched the app overrides; there it fills Window.Current with a page of a TextBlock, a Button,
// a TextBox and a ListView of three items, then activates the window. When the page has loaded, the app checks that layout gave each
// control a size and the list its items, then exits. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "uwp_xaml.h"

__declspec(dllimport) HRESULT WINAPI RoInitialize(int type);
__declspec(dllimport) HRESULT WINAPI RoGetActivationFactory(void *name, const GUID *iid, void **factory);
__declspec(dllimport) HRESULT WINAPI RoActivateInstance(void *name, void **instance);
__declspec(dllimport) HRESULT WINAPI WindowsCreateString(const WCHAR *text, UINT32 length, void **string);
__declspec(dllimport) HRESULT WINAPI WindowsDeleteString(void *string);

/* An interface pointer seen as its table of methods. */
typedef struct {
	void **table;
} object;

#define METHOD(self, index, type) ((type)((object *)(self))->table[index])

typedef ULONG (WINAPI *release_method)(object *);
typedef HRESULT (WINAPI *query_method)(object *, const GUID *, void **);
typedef HRESULT (WINAPI *object_method)(object *, object **);
typedef HRESULT (WINAPI *set_method)(object *, object *);
typedef HRESULT (WINAPI *string_method)(object *, void *);
typedef HRESULT (WINAPI *double_method)(object *, double *);
typedef HRESULT (WINAPI *count_method)(object *, UINT32 *);
typedef HRESULT (WINAPI *plain_method)(object *);
typedef HRESULT (WINAPI *compose_method)(object *, object *, object **, object **);
typedef HRESULT (WINAPI *event_method)(object *, object *, INT64 *);

static const GUID unknown_iid = {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID inspectable_iid = {0xaf86e2e0, 0xb12d, 0x4c6a, {0x9c, 0x5a, 0xd7, 0xaa, 0x65, 0x10, 0x1e, 0x90}};

static int failed, loaded;
static object *inner_application, *text_block, *button, *text_box, *list_view;

/* Built without the C library, so no memcmp for IsEqualGUID. */
static BOOL same(const GUID *left, const GUID *right)
{
	const UINT64 *a = (const UINT64 *)left, *b = (const UINT64 *)right;
	return a[0] == b[0] && a[1] == b[1];
}

static void fail(int code)
{
	if (!failed)
		failed = code;
}

static void *string(const WCHAR *text)
{
	void *made = NULL;
	WindowsCreateString(text, (UINT32)lstrlenW(text), &made);
	return made;
}

static object *factory(const WCHAR *name, const GUID *iid)
{
	void *class_name = string(name);
	object *found = NULL;
	const HRESULT result = RoGetActivationFactory(class_name, iid, (void **)&found);
	WindowsDeleteString(class_name);
	return SUCCEEDED(result) ? found : NULL;
}

/* A control of a composable class, made without an outer object, as the interface asked for. */
static object *compose(const WCHAR *name, const GUID *factory_iid, const GUID *iid)
{
	object *maker = factory(name, factory_iid), *inner = NULL, *instance = NULL, *wanted = NULL;
	if (!maker)
		return NULL;
	/* CreateInstance is the first method of every composable class's factory. */
	const HRESULT result = METHOD(maker, IButtonFactory_CreateInstance, compose_method)(maker, NULL, &inner, &instance);
	METHOD(maker, 2, release_method)(maker);
	if (FAILED(result) || !instance)
		return NULL;
	METHOD(instance, 0, query_method)(instance, iid, (void **)&wanted);
	METHOD(instance, 2, release_method)(instance);
	return wanted;
}

static object *as(object *self, const GUID *iid)
{
	object *wanted = NULL;
	return self && SUCCEEDED(METHOD(self, 0, query_method)(self, iid, (void **)&wanted)) ? wanted : NULL;
}

static double actual(object *control, int slot)
{
	object *element = as(control, &iid_IFrameworkElement);
	double value = 0;
	if (element)
		METHOD(element, slot, double_method)(element, &value);
	return value;
}

/* Loaded: layout has run over the page; each control has a size, the list its items. */
static HRESULT WINAPI on_loaded(object *self, object *sender, object *arguments)
{
	loaded++;
	if (actual(text_block, IFrameworkElement_get_ActualWidth) <= 0 || actual(text_block, IFrameworkElement_get_ActualHeight) <= 0)
		fail(9);
	if (actual(button, IFrameworkElement_get_ActualWidth) <= 0 || actual(text_box, IFrameworkElement_get_ActualWidth) <= 0 ||
		actual(list_view, IFrameworkElement_get_ActualHeight) <= 0)
		fail(10);
	object *items_control = as(list_view, &iid_IItemsControl), *items = NULL;
	UINT32 count = 0;
	if (!items_control || FAILED(METHOD(items_control, IItemsControl_get_Items, object_method)(items_control, &items)) || !items ||
		FAILED(METHOD(items, IVector_get_Size, count_method)(items, &count)) || count != 3)
		fail(11);
	object *application = as(inner_application, &iid_IApplication);
	if (!application || FAILED(METHOD(application, IApplication_Exit, plain_method)(application)))
		fail(12);
	return S_OK;
}

