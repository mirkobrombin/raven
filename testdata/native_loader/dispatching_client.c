// Microsoft.UI.Dispatching as Microsoft.UI.Xaml reaches it, through CoreMessagingXP.dll's DllGetActivationFactory: a queue for the
// calling thread, the Windows.System queue the thread then also has, RunEventLoop ended by EnqueueEventLoopExit and held by a
// DispatcherExitDeferral, a timer, and ShutdownQueue raising its four events in order. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winstring.h>

typedef struct {
	void **table;
} object;

#define METHOD(self, index, type) ((type)((object *)(self))->table[index])

typedef HRESULT (WINAPI *get_factory)(HSTRING, object **);
typedef HRESULT (WINAPI *query_method)(object *, const GUID *, void **);
typedef HRESULT (WINAPI *make_method)(object *, object **);
typedef HRESULT (WINAPI *name_method)(object *, HSTRING *);
typedef HRESULT (WINAPI *plain_method)(object *);
typedef HRESULT (WINAPI *enqueue_method)(object *, object *, boolean *);
typedef HRESULT (WINAPI *run_method)(object *, UINT32, object *);
typedef HRESULT (WINAPI *event_method)(object *, object *, INT64 *);

static const GUID controller_statics_iid = {0xf18d6145, 0x722b, 0x593d, {0xbc, 0xf2, 0xa6, 0x1e, 0x71, 0x3f, 0x00, 0x37}};
static const GUID controller2_iid = {0x4c68ee2a, 0x1cb1, 0x5591, {0xa3, 0xa2, 0x9b, 0x59, 0x0b, 0x8f, 0x8b, 0x9a}};
static const GUID queue3_iid = {0x14a7a175, 0x5c27, 0x5a35, {0xb0, 0x79, 0x21, 0x96, 0x0c, 0xf7, 0x64, 0xa8}};
static const GUID starting_iid = {0x32519be5, 0x072b, 0x5660, {0xa7, 0x0e, 0x88, 0x35, 0xc9, 0xb8, 0x15, 0x7d}};
static const GUID system_queue_iid = {0x603e88e4, 0xa338, 0x4ffe, {0xa4, 0x57, 0xa5, 0xcf, 0xb9, 0xce, 0xb8, 0x99}};
static const GUID system_statics_iid = {0xa96d83d7, 0x9371, 0x4517, {0x92, 0x45, 0xd0, 0x82, 0x4a, 0xc1, 0x2c, 0x74}};
static const GUID activation_factory_iid = {0x00000035, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

static object *queue, *queue3, *deferral, *starting_args;
static int calls_a, calls_b, post_b;
static char order[8];
static int ordered;

static HSTRING text(const WCHAR *value)
{
	HSTRING made = NULL;
	WindowsCreateString(value, (UINT32)lstrlenW(value), &made);
	return made;
}

static BOOL named(object *self, const WCHAR *wanted)
{
	HSTRING name = NULL;
	if (FAILED(METHOD(self, 4, name_method)(self, &name)))
		return FALSE;
	UINT32 length = 0;
	const WCHAR *raw = WindowsGetStringRawBuffer(name, &length);
	const BOOL same = length == (UINT32)lstrlenW(wanted) && CompareStringOrdinal(raw, (int)length, wanted, -1, FALSE) == CSTR_EQUAL;
	WindowsDeleteString(name);
	return same;
}

static HRESULT WINAPI any_query(object *self, const GUID *iid, void **out)
{
	*out = self;
	return S_OK;
}

static ULONG WINAPI one(object *self) { return 1; }

static HRESULT WINAPI work_b(object *self);
static void *work_b_table[] = {any_query, one, one, work_b};
static object work_b_object = {work_b_table};

/* A: ask the loop to end, then post B when asked to. */
static HRESULT WINAPI work_a(object *self)
{
	boolean posted = FALSE;
	calls_a++;
	METHOD(queue3, 6, plain_method)(queue3);
	if (post_b)
		METHOD(queue, 7, enqueue_method)(queue, &work_b_object, &posted);
	return S_OK;
}

/* B: let a loop held by the deferral end. */
static HRESULT WINAPI work_b(object *self)
{
	calls_b++;
	if (deferral)
		METHOD(deferral, 6, plain_method)(deferral);
	return S_OK;
}

static void *work_a_table[] = {any_query, one, one, work_a};
static object work_a_object = {work_a_table};

static HRESULT WINAPI note(object *self, char mark, object *args)
{
	if (ordered < 7)
		order[ordered++] = mark;
	if (args && !starting_args && SUCCEEDED(METHOD(args, 0, query_method)(args, &starting_iid, (void **)&starting_args)))
		return S_OK;
	return S_OK;
}

