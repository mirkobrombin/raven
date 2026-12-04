// Microsoft.UI.Composition as Microsoft.UI.Xaml reaches it, through dcompi.dll's DllGetActivationFactory: a compositor answers its
// Microsoft interfaces, among them ICompositor without CreateTargetForCurrentView and ICompositionObject without get_Dispatcher, and the
// visuals it makes answer theirs, keep a size and take children. CompositionEasingFunction's statics make easing functions that keep
// what they were made with, and the compositor's factory makes an interop compositor: a DirectComposition device that is also a compositor,
// whose visuals name it as theirs. Both answer the later versions of ICompositor, and the compositor makes easing functions itself.
// The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winstring.h>

typedef struct {
	void **table;
} object;

#define METHOD(self, index, type) ((type)((object *)(self))->table[index])

typedef struct {
	float x, y;
} vector2;

typedef HRESULT (WINAPI *get_factory)(HSTRING, object **);
typedef HRESULT (WINAPI *query_method)(object *, const GUID *, void **);
typedef HRESULT (WINAPI *make_method)(object *, object **);
typedef HRESULT (WINAPI *put_size_method)(object *, vector2);
typedef HRESULT (WINAPI *get_size_method)(object *, vector2 *);
typedef HRESULT (WINAPI *insert_method)(object *, object *);
typedef HRESULT (WINAPI *count_method)(object *, INT32 *);
typedef HRESULT (WINAPI *bezier_method)(object *, object *, vector2, vector2, object **);
typedef HRESULT (WINAPI *bounce_method)(object *, object *, INT32, INT32, float, object **);
typedef HRESULT (WINAPI *point_method)(object *, vector2 *);
typedef HRESULT (WINAPI *interop_method)(object *, object *, object *, const GUID *, object **);

static const GUID compositor_iid = {0x95213c13, 0xc4cb, 0x57de, {0xb2, 0x67, 0xd2, 0x1a, 0xb9, 0x01, 0xae, 0x38}};
static const GUID object_iid = {0x0e583d49, 0xfb5e, 0x5481, {0xa4, 0x26, 0xd3, 0xc4, 0x1e, 0x05, 0x9a, 0x5a}};
static const GUID visual_iid = {0xc0eeab6c, 0xc897, 0x5ac6, {0xa1, 0xc9, 0x63, 0xab, 0xd5, 0x05, 0x5b, 0x9b}};
static const GUID container_iid = {0xc70dbce1, 0x2c2f, 0x5d8e, {0x91, 0xa4, 0xaa, 0xe1, 0x12, 0x1e, 0x61, 0x86}};
static const GUID collection_iid = {0xd002896d, 0x67d8, 0x5f69, {0xab, 0x70, 0x58, 0x1f, 0xa3, 0xbf, 0x37, 0x0f}};
static const GUID easing_statics_iid = {0x9d4b87ff, 0x6dca, 0x5ce2, {0xb6, 0x9c, 0xe5, 0x27, 0x05, 0xb0, 0xfe, 0xf4}};
static const GUID bezier_iid = {0x35e7fcde, 0xf9ce, 0x590a, {0x8b, 0x88, 0x64, 0xa8, 0x2a, 0x6b, 0x4b, 0x48}};
static const GUID bounce_iid = {0xfa11f3c0, 0x697b, 0x562f, {0xaf, 0x46, 0xc6, 0xaf, 0x66, 0x6b, 0x6e, 0xc4}};
static const GUID interop_factory_iid = {0xffcdc0ea, 0xb528, 0x4bfa, {0xa3, 0x15, 0x2f, 0x11, 0xf1, 0xc5, 0xe8, 0xf9}};
static const GUID device2_iid = {0x75f6468d, 0x1b8e, 0x447c, {0x9b, 0xc6, 0x75, 0xfe, 0xa8, 0x0b, 0x5b, 0x25}};
static const GUID compositor2_iid = {0xa9ffedad, 0x3982, 0x576d, {0xa3, 0x8a, 0xc8, 0x88, 0xff, 0x60, 0x58, 0x19}};
static const GUID compositor5_iid = {0xbb52d644, 0xa030, 0x5c19, {0xb8, 0x83, 0x57, 0x7d, 0xed, 0x73, 0x9a, 0xe7}};
static const GUID compositor6_iid = {0x5fd20200, 0xc188, 0x5737, {0xb5, 0x67, 0x5e, 0x61, 0x74, 0x1a, 0xf1, 0x9c}};
static const GUID step_iid = {0xc7b1d4cf, 0xc562, 0x56b3, {0xb4, 0xe6, 0xb2, 0x13, 0x26, 0x16, 0x5f, 0x71}};
static const GUID linear_iid = {0x79bfeef6, 0x70c7, 0x50a6, {0xbb, 0x3a, 0x0e, 0x96, 0x36, 0x14, 0x86, 0x95}};
static const GUID unknown_iid = {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

static object *as(object *self, const GUID *iid)
{
	object *wanted = NULL;
	return self && SUCCEEDED(METHOD(self, 0, query_method)(self, iid, (void **)&wanted)) ? wanted : NULL;
}

int raven_entry(void)
{
	HMODULE module = LoadLibraryW(L"dcompi.dll");
	get_factory get = module ? (get_factory)GetProcAddress(module, "DllGetActivationFactory") : NULL;
	if (!get)
		return 1;
	HSTRING name = NULL;
	WindowsCreateString(L"Microsoft.UI.Composition.Compositor", 35, &name);
	object *factory = NULL, *made = NULL;
	if (FAILED(get(name, &factory)) || !factory || FAILED(METHOD(factory, 6, make_method)(factory, &made)) || !made)
		return 2;
	object *compositor = as(made, &compositor_iid);
	if (!compositor)
		return 3;

	// CreateContainerVisual and CreateSpriteVisual sit where they sit in the Windows interface; the visual answers the Microsoft ones.
	object *container = NULL, *sprite = NULL;
	if (FAILED(METHOD(compositor, 9, make_method)(compositor, &container)) || !as(container, &container_iid) ||
		FAILED(METHOD(compositor, 22, make_method)(compositor, &sprite)) || !sprite)
		return 4;
	object *visual = as(sprite, &visual_iid);
	const vector2 size = {64, 48};
	vector2 kept = {0, 0};
	if (!visual || FAILED(METHOD(visual, 36, put_size_method)(visual, size)) || FAILED(METHOD(visual, 35, get_size_method)(visual, &kept)) ||
		kept.x != 64 || kept.y != 48)
		return 5;

	// ICompositionObject without get_Dispatcher: get_Compositor is its first method, and gives the same compositor.
	object *base = as(sprite, &object_iid), *owner = NULL;
	if (!base || FAILED(METHOD(base, 6, make_method)(base, &owner)) || !owner || as(owner, &unknown_iid) != as(compositor, &unknown_iid))
		return 6;

	object *children = NULL;
	INT32 count = 0;
	if (FAILED(METHOD(as(container, &container_iid), 6, make_method)(as(container, &container_iid), &children)) || !as(children, &collection_iid) ||
		FAILED(METHOD(as(children, &collection_iid), 9, insert_method)(as(children, &collection_iid), visual)) ||
		FAILED(METHOD(as(children, &collection_iid), 6, count_method)(as(children, &collection_iid), &count)) || count != 1)
		return 7;

	HSTRING easing_name = NULL;
	WindowsCreateString(L"Microsoft.UI.Composition.CompositionEasingFunction", 50, &easing_name);
	object *easing_factory = NULL, *bezier = NULL, *bounce = NULL;
	if (FAILED(get(easing_name, &easing_factory)) || !easing_factory)
		return 8;
	object *easing = as(easing_factory, &easing_statics_iid);
	const vector2 first = {0.1f, 0.9f}, second = {0.2f, 1.0f};
	vector2 point = {0, 0};
	if (!easing || FAILED(METHOD(easing, 6, bezier_method)(easing, compositor, first, second, &bezier)) ||
		FAILED(METHOD(as(bezier, &bezier_iid), 7, point_method)(as(bezier, &bezier_iid), &point)) || point.x != 0.2f || point.y != 1.0f)
		return 9;
	INT32 bounces = 0;
	if (FAILED(METHOD(easing, 11, bounce_method)(easing, compositor, 2, 3, 2.5f, &bounce)) ||
		FAILED(METHOD(as(bounce, &bounce_iid), 7, count_method)(as(bounce, &bounce_iid), &bounces)) || bounces != 3)
		return 10;

	object *maker = as(factory, &interop_factory_iid), *device = NULL, *made_visual = NULL, *named = NULL;
	if (!maker || FAILED(METHOD(maker, 6, interop_method)(maker, NULL, NULL, &device2_iid, &device)) || !device)
		return 11;
	object *interop = as(device, &compositor_iid);
	if (!interop || FAILED(METHOD(interop, 22, make_method)(interop, &made_visual)) || !made_visual ||
		FAILED(METHOD(as(made_visual, &object_iid), 6, make_method)(as(made_visual, &object_iid), &named)) ||
		as(named, &unknown_iid) != as(device, &unknown_iid))
		return 12;

	object *compositor2 = as(made, &compositor2_iid), *step = NULL, *linear = NULL;
	INT32 steps = 0;
	if (!compositor2 || !as(made, &compositor5_iid) || !as(made, &compositor6_iid) || !as(device, &compositor2_iid) ||
		FAILED(METHOD(compositor2, 17, make_method)(compositor2, &step)) ||
		FAILED(METHOD(as(step, &step_iid), 14, count_method)(as(step, &step_iid), &steps)) || steps != 1)
		return 13;
	if (FAILED(METHOD(compositor, 17, make_method)(compositor, &linear)) || !as(linear, &linear_iid))
		return 14;
	return 0;
}
