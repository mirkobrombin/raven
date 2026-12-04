// Microsoft.UI.Composition as Microsoft.UI.Xaml reaches it, through dcompi.dll's DllGetActivationFactory: a compositor answers its
// Microsoft interfaces, among them ICompositor without CreateTargetForCurrentView and ICompositionObject without get_Dispatcher, and the
// visuals it makes answer theirs, keep a size and take children. The exit code names the first check that failed.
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

static const GUID compositor_iid = {0x95213c13, 0xc4cb, 0x57de, {0xb2, 0x67, 0xd2, 0x1a, 0xb9, 0x01, 0xae, 0x38}};
static const GUID object_iid = {0x0e583d49, 0xfb5e, 0x5481, {0xa4, 0x26, 0xd3, 0xc4, 0x1e, 0x05, 0x9a, 0x5a}};
static const GUID visual_iid = {0xc0eeab6c, 0xc897, 0x5ac6, {0xa1, 0xc9, 0x63, 0xab, 0xd5, 0x05, 0x5b, 0x9b}};
static const GUID container_iid = {0xc70dbce1, 0x2c2f, 0x5d8e, {0x91, 0xa4, 0xaa, 0xe1, 0x12, 0x1e, 0x61, 0x86}};
static const GUID collection_iid = {0xd002896d, 0x67d8, 0x5f69, {0xab, 0x70, 0x58, 0x1f, 0xa3, 0xbf, 0x37, 0x0f}};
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
	return 0;
}
