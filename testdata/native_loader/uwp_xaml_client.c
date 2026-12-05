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
static const GUID agile_iid = {0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}};
static const GUID inspectable_iid = {0xaf86e2e0, 0xb12d, 0x4c6a, {0x9c, 0x5a, 0xd7, 0xaa, 0x65, 0x10, 0x1e, 0x90}};

static int failed, loaded;
static object *inner_application, *text_block, *button, *text_box, *list_view;

/* Built without the C library, so no memcmp for IsEqualGUID. */
static BOOL same(const GUID *left, const GUID *right)
{
	const UINT64 *a = (const UINT64 *)left, *b = (const UINT64 *)right;
	return a[0] == b[0] && a[1] == b[1];
}

// The app stays in its message loop when a step fails, so the step is also written where the debug output shows it.
static void fail(int code)
{
	char text[] = "uwp_xaml_client: step 00 failed\n";
	if (failed)
		return;
	failed = code;
	text[22] = (char)('0' + code / 10 % 10);
	text[23] = (char)('0' + code % 10);
	OutputDebugStringA(text);
}

static void *string(const WCHAR *text)
{
	void *made = NULL;
	WindowsCreateString(text, (UINT32)lstrlenW(text), &made);
	return made;
}

/* Says which class failed and how, for the test's log: the name, then the result in hexadecimal. */
static void report(const WCHAR *name, HRESULT result)
{
	char line[160];
	int length = 0;
	while (*name && length < 120)
		line[length++] = (char)*name++;
	line[length++] = ' ';
	for (int shift = 28; shift >= 0; shift -= 4)
		line[length++] = "0123456789abcdef"[((unsigned)result >> shift) & 15];
	line[length++] = '\n';
	line[length] = 0;
	OutputDebugStringA(line);
}

static object *factory(const WCHAR *name, const GUID *iid)
{
	void *class_name = string(name);
	object *found = NULL;
	const HRESULT result = RoGetActivationFactory(class_name, iid, (void **)&found);
	WindowsDeleteString(class_name);
	if (FAILED(result))
		report(name, result);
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
	if (FAILED(result) || !instance) {
		report(name, result);
		return NULL;
	}
	const HRESULT found = METHOD(instance, 0, query_method)(instance, iid, (void **)&wanted);
	METHOD(instance, 2, release_method)(instance);
	if (FAILED(found))
		report(name, found);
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

/* A delegate as an object of its own: IUnknown's three methods, then Invoke. It answers IUnknown, IAgileObject and its own
 * interface only, as WinUI asks every object it holds for IReferenceTrackerTarget. */
static object loaded_handler, start_callback;

static HRESULT WINAPI delegate_query(object *self, const GUID *iid, void **out)
{
	const GUID *own = self == &loaded_handler ? &iid_RoutedEventHandler : &iid_ApplicationInitializationCallback;
	if (same(iid, &unknown_iid) || same(iid, &agile_iid) || same(iid, own)) {
		*out = self;
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG WINAPI delegate_count(object *self)
{
	return 1;
}

static void *loaded_table[] = {delegate_query, delegate_count, delegate_count, [RoutedEventHandler_Invoke] = on_loaded};
static object loaded_handler = {loaded_table};

static object *add(object *panel_children, object *control)
{
	if (control && FAILED(METHOD(panel_children, IVector_Append, set_method)(panel_children, control)))
		fail(7);
	return control;
}

static HRESULT build_page(void)
{
	object *panel = compose(L"Windows.UI.Xaml.Controls.StackPanel", &iid_IStackPanelFactory, &iid_IPanel), *children = NULL;
	if (!panel || FAILED(METHOD(panel, IPanel_get_Children, object_method)(panel, &children)) || !children)
		return 5;
	void *name = string(L"Windows.UI.Xaml.Controls.TextBlock");
	object *made = NULL;
	RoActivateInstance(name, (void **)&made);
	WindowsDeleteString(name);
	text_block = add(children, as(made, &iid_IUIElement));
	object *block = as(made, &iid_ITextBlock);
	if (!block || FAILED(METHOD(block, ITextBlock_put_Text, string_method)(block, string(L"Raven"))))
		return 20;
	button = add(children, compose(L"Windows.UI.Xaml.Controls.Button", &iid_IButtonFactory, &iid_IUIElement));
	object *content = as(button, &iid_IContentControl);
	object *values = factory(L"Windows.Foundation.PropertyValue", &iid_IPropertyValueStatics), *label = NULL;
	if (!content || !values || FAILED(METHOD(values, IPropertyValueStatics_CreateString, HRESULT (WINAPI *)(object *, void *, object **))(
		values, string(L"Press"), &label)))
		return 21;
	if (FAILED(METHOD(content, IContentControl_put_Content, set_method)(content, label)))
		return 22;
	text_box = add(children, compose(L"Windows.UI.Xaml.Controls.TextBox", &iid_ITextBoxFactory, &iid_IUIElement));
	object *box = as(text_box, &iid_ITextBox);
	if (!box)
		return 23;
	const HRESULT typed = METHOD(box, ITextBox_put_Text, string_method)(box, string(L"typed"));
	if (FAILED(typed)) {
		report(L"TextBox.Text", typed);
		return 25;
	}
	list_view = add(children, compose(L"Windows.UI.Xaml.Controls.ListView", &iid_IListViewFactory, &iid_IUIElement));
	object *items_control = as(list_view, &iid_IItemsControl), *items = NULL;
	if (!items_control || FAILED(METHOD(items_control, IItemsControl_get_Items, object_method)(items_control, &items)) || !items)
		return 24;
	static const WCHAR *const entries[] = {L"First", L"Second", L"Third"};
	for (int index = 0; index < 3; index++) {
		object *entry = NULL;
		METHOD(values, IPropertyValueStatics_CreateString, HRESULT (WINAPI *)(object *, void *, object **))(values, string(entries[index]), &entry);
		add(items, entry);
	}
	object *page = as(panel, &iid_IFrameworkElement);
	INT64 token = 0;
	if (!page || FAILED(METHOD(page, IFrameworkElement_add_Loaded, event_method)(page, &loaded_handler, &token)))
		return 8;
	object *windows = factory(L"Windows.UI.Xaml.Window", &iid_IWindowStatics), *window = NULL;
	if (!windows || FAILED(METHOD(windows, IWindowStatics_get_Current, object_method)(windows, &window)) || !window)
		return 4;
	if (FAILED(METHOD(window, IWindow_put_Content, set_method)(window, as(panel, &iid_IUIElement))))
		return 13;
	if (FAILED(METHOD(window, IWindow_Activate, plain_method)(window)))
		return 14;
	return 0;
}

/* The app: IInspectable and IApplicationOverrides of its own, everything else from the Application it composes. */
static HRESULT WINAPI app_query(object *self, const GUID *iid, void **out)
{
	if (same(iid, &unknown_iid) || same(iid, &inspectable_iid) || same(iid, &iid_IApplicationOverrides)) {
		*out = self;
		return S_OK;
	}
	return METHOD(inner_application, 0, query_method)(inner_application, iid, out);
}

static ULONG WINAPI app_count(object *self)
{
	return 1;
}

static HRESULT WINAPI app_iids(object *self, ULONG *count, GUID **iids)
{
	*count = 0;
	*iids = NULL;
	return S_OK;
}

static HRESULT WINAPI app_class_name(object *self, void **name)
{
	*name = string(L"Raven.XamlFixture.App");
	return S_OK;
}

static HRESULT WINAPI app_trust(object *self, INT32 *level)
{
	*level = 0;
	return S_OK;
}

static HRESULT WINAPI app_launched(object *self, object *arguments)
{
	const HRESULT built = build_page();
	if (built)
		fail((int)built);
	return S_OK;
}

/* The other activations: the base class does nothing on them, and neither does the app. */
static HRESULT WINAPI app_other(object *self, object *arguments)
{
	return S_OK;
}

/* The overrides' slots are filled when the app starts. */
static void *app_table[IApplicationOverrides_OnWindowCreated + 1] = {app_query, app_count, app_count, app_iids, app_class_name, app_trust};
static object app = {app_table};

static HRESULT WINAPI on_start(object *self, object *parameters)
{
	object *applications = factory(L"Windows.UI.Xaml.Application", &iid_IApplicationFactory), *instance = NULL;
	if (!applications || FAILED(METHOD(applications, IApplicationFactory_CreateInstance, compose_method)(applications, &app,
		&inner_application, &instance)) || !inner_application)
		fail(3);
	return S_OK;
}

static void *start_table[] = {delegate_query, delegate_count, delegate_count, [ApplicationInitializationCallback_Invoke] = on_start};
static object start_callback = {start_table};

int raven_entry(void)
{
	if (FAILED(RoInitialize(1)))
		return 15;
	for (int slot = 6; slot <= IApplicationOverrides_OnWindowCreated; slot++)
		app_table[slot] = slot == IApplicationOverrides_OnLaunched ? (void *)app_launched : (void *)app_other;
	object *applications = factory(L"Windows.UI.Xaml.Application", &iid_IApplicationStatics);
	if (!applications)
		return 1;
	if (FAILED(METHOD(applications, IApplicationStatics_Start, set_method)(applications, &start_callback)))
		return 2;
	if (failed)
		return failed;
	return loaded ? 0 : 16;
}
