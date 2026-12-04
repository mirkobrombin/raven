// Microsoft.UI.Dispatching as Microsoft.UI.Xaml reaches it, through CoreMessagingXP.dll's DllGetActivationFactory: a queue for the
// calling thread, the Windows.System queue the thread then also has, RunEventLoop ended by EnqueueEventLoopExit and held by a
// DispatcherExitDeferral, a timer that another thread starts ticking on the queue's thread, ShutdownQueue raising its four events in
// order, and a weak reference to the queue, which resolves to it while it lives and to nothing once it has gone. The exit code names
// the first check that failed.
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
typedef HRESULT (WINAPI *resolve_method)(object *, const GUID *, object **);
typedef ULONG (WINAPI *release_method)(object *);

static const GUID controller_statics_iid = {0xf18d6145, 0x722b, 0x593d, {0xbc, 0xf2, 0xa6, 0x1e, 0x71, 0x3f, 0x00, 0x37}};
static const GUID controller2_iid = {0x4c68ee2a, 0x1cb1, 0x5591, {0xa3, 0xa2, 0x9b, 0x59, 0x0b, 0x8f, 0x8b, 0x9a}};
static const GUID queue3_iid = {0x14a7a175, 0x5c27, 0x5a35, {0xb0, 0x79, 0x21, 0x96, 0x0c, 0xf7, 0x64, 0xa8}};
static const GUID starting_iid = {0x32519be5, 0x072b, 0x5660, {0xa7, 0x0e, 0x88, 0x35, 0xc9, 0xb8, 0x15, 0x7d}};
static const GUID system_queue_iid = {0x603e88e4, 0xa338, 0x4ffe, {0xa4, 0x57, 0xa5, 0xcf, 0xb9, 0xce, 0xb8, 0x99}};
static const GUID system_statics_iid = {0xa96d83d7, 0x9371, 0x4517, {0x92, 0x45, 0xd0, 0x82, 0x4a, 0xc1, 0x2c, 0x74}};
static const GUID queue_iid = {0xf6ebf8fa, 0xbe1c, 0x5bf6, {0xa4, 0x67, 0x73, 0xda, 0x28, 0x73, 0x8a, 0xe8}};
static const GUID weak_source_iid = {0x00000038, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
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

static HRESULT WINAPI on_starting(object *self, object *sender, object *args) { return note(self, 'S', args); }
static HRESULT WINAPI on_framework_starting(object *self, object *sender, object *args) { return note(self, 'F', NULL); }
static HRESULT WINAPI on_framework_completed(object *self, object *sender, object *args) { return note(self, 'f', NULL); }
static HRESULT WINAPI on_completed(object *self, object *sender, object *args) { return note(self, 'C', NULL); }

static void *starting_table[] = {any_query, one, one, on_starting};
static void *framework_starting_table[] = {any_query, one, one, on_framework_starting};
static void *framework_completed_table[] = {any_query, one, one, on_framework_completed};
static void *completed_table[] = {any_query, one, one, on_completed};
static object starting_handler = {starting_table}, framework_starting_handler = {framework_starting_table};
static object framework_completed_handler = {framework_completed_table}, completed_handler = {completed_table};

/* The timer's tick: where it ran, then the end of the loop that waits for it. */
static DWORD tick_thread;
static int ticks, gave_up;

static HRESULT WINAPI on_tick(object *self, object *sender, object *args)
{
	ticks++;
	tick_thread = GetCurrentThreadId();
	METHOD(queue3, 6, plain_method)(queue3);
	return S_OK;
}

static void *tick_table[] = {any_query, one, one, on_tick};
static object tick_handler = {tick_table};

/* Ends the loop when the tick never comes. */
static HRESULT WINAPI give_up(object *self)
{
	if (!ticks) {
		gave_up = 1;
		METHOD(queue3, 6, plain_method)(queue3);
	}
	return S_OK;
}

static void *give_up_table[] = {any_query, one, one, give_up};
static object give_up_object = {give_up_table};

/* Another thread starts the timer, as microsoft-ui-xaml's render thread does to have the UI thread ticked. */
static DWORD WINAPI start_elsewhere(void *timer)
{
	boolean posted = FALSE;
	METHOD(timer, 11, plain_method)(timer);
	Sleep(3000);
	METHOD(queue, 7, enqueue_method)(queue, &give_up_object, &posted);
	return 0;
}

static object *factory(get_factory get, const WCHAR *name, const GUID *iid)
{
	object *made = NULL, *wanted = NULL;
	HSTRING class_name = text(name);
	const HRESULT result = get(class_name, &made);
	WindowsDeleteString(class_name);
	if (FAILED(result) || FAILED(METHOD(made, 0, query_method)(made, iid, (void **)&wanted)))
		return NULL;
	return wanted;
}

int raven_entry(void)
{
	HMODULE xp = LoadLibraryW(L"CoreMessagingXP.dll"), system = LoadLibraryW(L"coremessaging.dll");
	get_factory get = xp ? (get_factory)GetProcAddress(xp, "DllGetActivationFactory") : NULL;
	get_factory get_system = system ? (get_factory)GetProcAddress(system, "DllGetActivationFactory") : NULL;
	if (!get || !get_system)
		return 1;
	object *statics = factory(get, L"Microsoft.UI.Dispatching.DispatcherQueueController", &controller_statics_iid), *controller = NULL;
	if (!statics || FAILED(METHOD(statics, 7, make_method)(statics, &controller)) || !controller)
		return 2;
	if (FAILED(METHOD(controller, 6, make_method)(controller, &queue)) || !queue || !named(queue, L"Microsoft.UI.Dispatching.DispatcherQueue"))
		return 3;
	object *other = NULL;
	if (SUCCEEDED(METHOD(queue, 0, query_method)(queue, &system_queue_iid, (void **)&other)))
		return 4;
	object *system_statics = factory(get_system, L"Windows.System.DispatcherQueue", &system_statics_iid), *system_queue = NULL;
	if (!system_statics || FAILED(METHOD(system_statics, 6, make_method)(system_statics, &system_queue)) || !system_queue)
		return 5;

	// RunEventLoop ends at A's request.
	boolean posted = FALSE;
	if (FAILED(METHOD(queue, 0, query_method)(queue, &queue3_iid, (void **)&queue3)) ||
		FAILED(METHOD(queue, 7, enqueue_method)(queue, &work_a_object, &posted)) || !posted || FAILED(METHOD(queue3, 8, plain_method)(queue3)) ||
		calls_a != 1 || calls_b)
		return 6;

	// Held by a deferral, the loop runs on after A's request until B, posted after that request, completes it; a completed deferral holds
	// nothing.
	post_b = 1;
	object *deferral_factory = factory(get, L"Microsoft.UI.Dispatching.DispatcherExitDeferral", &activation_factory_iid);
	if (!deferral_factory || FAILED(METHOD(deferral_factory, 6, make_method)(deferral_factory, &deferral)) || !deferral)
		return 7;
	if (FAILED(METHOD(queue, 7, enqueue_method)(queue, &work_a_object, &posted)) || FAILED(METHOD(queue3, 9, run_method)(queue3, 0, deferral)) ||
		calls_a != 2 || calls_b != 1)
		return 8;
	calls_a = calls_b = 0;
	if (FAILED(METHOD(queue, 7, enqueue_method)(queue, &work_a_object, &posted)) || FAILED(METHOD(queue3, 9, run_method)(queue3, 0, deferral)) ||
		calls_a != 1 || calls_b)
		return 9;

	object *timer = NULL;
	if (FAILED(METHOD(queue, 6, make_method)(queue, &timer)) || !timer || !named(timer, L"Microsoft.UI.Dispatching.DispatcherQueueTimer"))
		return 10;
	// Started from another thread, the timer ticks on the queue's thread.
	INT64 tick_token = 0;
	if (FAILED(METHOD(timer, 10, HRESULT (WINAPI *)(object *, boolean))(timer, FALSE)) ||
		FAILED(METHOD(timer, 7, HRESULT (WINAPI *)(object *, INT64))(timer, 0)) ||
		FAILED(METHOD(timer, 13, event_method)(timer, &tick_handler, &tick_token)))
		return 17;
	HANDLE starter = CreateThread(NULL, 0, start_elsewhere, timer, 0, NULL);
	if (!starter || FAILED(METHOD(queue3, 8, plain_method)(queue3)))
		return 18;
	WaitForSingleObject(starter, INFINITE);
	CloseHandle(starter);
	if (gave_up || ticks != 1 || tick_thread != GetCurrentThreadId())
		return 19;

	// ShutdownQueue raises ShutdownStarting, FrameworkShutdownStarting, FrameworkShutdownCompleted and ShutdownCompleted in that order.
	INT64 token = 0;
	object *controller2 = NULL;
	if (FAILED(METHOD(queue, 9, event_method)(queue, &starting_handler, &token)) ||
		FAILED(METHOD(queue, 11, event_method)(queue, &completed_handler, &token)) ||
		FAILED(METHOD(queue3, 10, event_method)(queue3, &framework_starting_handler, &token)) ||
		FAILED(METHOD(queue3, 12, event_method)(queue3, &framework_completed_handler, &token)))
		return 11;
	if (FAILED(METHOD(controller, 0, query_method)(controller, &controller2_iid, (void **)&controller2)) ||
		FAILED(METHOD(controller2, 6, plain_method)(controller2)))
		return 12;
	if (lstrcmpA(order, "SFfC") || !starting_args)
		return 13;
	if (FAILED(METHOD(queue, 7, enqueue_method)(queue, &work_a_object, &posted)) || posted)
		return 14;

	object *source = NULL, *weak = NULL, *resolved = NULL;
	if (FAILED(METHOD(queue, 0, query_method)(queue, &weak_source_iid, (void **)&source)) || FAILED(METHOD(source, 3, make_method)(source, &weak)) ||
		!weak || FAILED(METHOD(weak, 3, resolve_method)(weak, &queue_iid, &resolved)) || resolved != queue)
		return 15;
	METHOD(resolved, 2, release_method)(resolved);
	METHOD(source, 2, release_method)(source);
	METHOD(controller2, 2, release_method)(controller2);
	METHOD(controller, 2, release_method)(controller);
	METHOD(timer, 2, release_method)(timer);
	METHOD(queue3, 2, release_method)(queue3);
	METHOD(queue, 2, release_method)(queue);
	if (FAILED(METHOD(weak, 3, resolve_method)(weak, &queue_iid, &resolved)) || resolved)
		return 16;
	return 0;
}
