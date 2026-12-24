/* A film of one second, 64x48 at 10 pictures a second with mono sound, whose path is the last word of the command line, played by the
 * filter graph of quartz.dll in a window of this program, and the lists of filters that devenum.dll and the filter mapper keep. The exit
 * code is the line of the first check that failed. */
#define INITGUID
#define COBJMACROS
#define NO_DSHOW_STRSAFE
#include <windows.h>
#include <dshow.h>
#include <d3d9.h>
#include <vmr9.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

enum { TENTH = 1000000, TOLD = WM_APP + 7 };

DEFINE_GUID(CLSID_Nothing, 0x5a1b2c3d, 0x1111, 0x2222, 0x33, 0x33, 0x44, 0x44, 0x55, 0x55, 0x66, 0x66);

/* ---- lists ---- */

/* How many filters of a list have a class and a name; `wanted` counts the ones of one class. */
static int count_filters(IEnumMoniker *list, REFCLSID wanted, ULONG *all, ULONG *matching)
{
	IMoniker *one;
	*all = *matching = 0;
	while (IEnumMoniker_Next(list, 1, &one, NULL) == S_OK) {
		IPropertyBag *bag;
		VARIANT name, class;
		CLSID identity;
		CHECK(IMoniker_BindToStorage(one, NULL, NULL, &IID_IPropertyBag, (void **)&bag) == S_OK);
		VariantInit(&name);
		VariantInit(&class);
		CHECK(IPropertyBag_Read(bag, L"FriendlyName", &name, NULL) == S_OK && name.vt == VT_BSTR && SysStringLen(name.bstrVal));
		CHECK(IPropertyBag_Read(bag, L"CLSID", &class, NULL) == S_OK && CLSIDFromString(class.bstrVal, &identity) == S_OK);
		*matching += IsEqualGUID(&identity, wanted);
		++*all;
		VariantClear(&name);
		VariantClear(&class);
		IPropertyBag_Release(bag);
		IMoniker_Release(one);
	}
	return 0;
}

static int check_devices(void)
{
	ICreateDevEnum *devices;
	IEnumMoniker *list;
	IBindCtx *context;
	IMoniker *one, *same;
	IBaseFilter *filter;
	WCHAR *name;
	ULONG all, matching, used;
	int line;
	CHECK(CoCreateInstance(&CLSID_SystemDeviceEnum, NULL, CLSCTX_INPROC_SERVER, &IID_ICreateDevEnum, (void **)&devices) == S_OK);
	CHECK(ICreateDevEnum_CreateClassEnumerator(devices, &CLSID_VideoInputDeviceCategory, &list, 0) == S_FALSE && !list);
	CHECK(ICreateDevEnum_CreateClassEnumerator(devices, &CLSID_AudioRendererCategory, &list, 0) == S_OK);
	if ((line = count_filters(list, &CLSID_DSoundRender, &all, &matching)))
		return line;
	CHECK(all >= 1 && matching == 1);
	CHECK(IEnumMoniker_Reset(list) == S_OK && IEnumMoniker_Next(list, 1, &one, NULL) == S_OK);
	CHECK(IMoniker_GetDisplayName(one, NULL, NULL, &name) == S_OK);
	CHECK(CreateBindCtx(0, &context) == S_OK && MkParseDisplayName(context, name, &used, &same) == S_OK && used == (ULONG)lstrlenW(name));
	CHECK(IMoniker_IsEqual(one, same) == S_OK);
	CHECK(IMoniker_BindToObject(same, NULL, NULL, &IID_IBaseFilter, (void **)&filter) == S_OK);
	IBaseFilter_Release(filter);
	CoTaskMemFree(name);
	IBindCtx_Release(context);
	IMoniker_Release(same);
	IMoniker_Release(one);
	IEnumMoniker_Release(list);
	CHECK(ICreateDevEnum_Release(devices) == 0);
	return 0;
}

static int check_mapper(void)
{
	const REGPINTYPES types[] = {{&MEDIATYPE_Video, &MEDIASUBTYPE_YUY2}, {&MEDIATYPE_Video, &MEDIASUBTYPE_RGB24}};
	const REGFILTERPINS2 pins[] = {{0, 1, 2, types, 0, NULL, NULL}, {REG_PINFLAG_B_OUTPUT, 1, 1, types + 1, 0, NULL, NULL}};
	const GUID video[] = {MEDIATYPE_Video, MEDIASUBTYPE_YUY2}, other[] = {MEDIATYPE_Video, MEDIASUBTYPE_NV12};
	REGFILTER2 about = {2, MERIT_NORMAL};
	IFilterMapper2 *mapper;
	IMoniker *moniker = NULL;
	IEnumMoniker *list;
	ULONG all, matching;
	int line;
	about.cPins2 = 2;
	about.rgPins2 = pins;
	CHECK(CoCreateInstance(&CLSID_FilterMapper2, NULL, CLSCTX_INPROC_SERVER, &IID_IFilterMapper2, (void **)&mapper) == S_OK);
	CHECK(IFilterMapper2_RegisterFilter(mapper, &CLSID_Nothing, L"Nothing", &moniker, NULL, NULL, &about) == S_OK && moniker);
	IMoniker_Release(moniker);
	CHECK(IFilterMapper2_EnumMatchingFilters(mapper, &list, 0, TRUE, MERIT_NORMAL, TRUE, 1, video, NULL, NULL, FALSE, TRUE, 0, NULL, NULL, NULL) == S_OK);
	if ((line = count_filters(list, &CLSID_Nothing, &all, &matching)))
		return line;
	CHECK(matching == 1);
	IEnumMoniker_Release(list);
	CHECK(IFilterMapper2_EnumMatchingFilters(mapper, &list, 0, TRUE, MERIT_NORMAL, TRUE, 1, other, NULL, NULL, FALSE, TRUE, 0, NULL, NULL, NULL) == S_OK);
	if ((line = count_filters(list, &CLSID_Nothing, &all, &matching)))
		return line;
	CHECK(!matching);
	IEnumMoniker_Release(list);
	CHECK(IFilterMapper2_UnregisterFilter(mapper, NULL, NULL, &CLSID_Nothing) == S_OK);
	CHECK(IFilterMapper2_EnumMatchingFilters(mapper, &list, 0, FALSE, MERIT_NORMAL, TRUE, 1, video, NULL, NULL, FALSE, FALSE, 0, NULL, NULL, NULL) == S_OK);
	if ((line = count_filters(list, &CLSID_Nothing, &all, &matching)))
		return line;
	CHECK(!matching);
	IEnumMoniker_Release(list);
	CHECK(IFilterMapper2_Release(mapper) == 0);
	return 0;
}

/* ---- the clock ---- */

static int check_clock(void)
{
	IReferenceClock *clock;
	REFERENCE_TIME before, after;
	DWORD_PTR cookie;
	const HANDLE rings = CreateEventW(NULL, FALSE, FALSE, NULL);
	CHECK(CoCreateInstance(&CLSID_SystemClock, NULL, CLSCTX_INPROC_SERVER, &IID_IReferenceClock, (void **)&clock) == S_OK);
	CHECK(SUCCEEDED(IReferenceClock_GetTime(clock, &before)));
	CHECK(IReferenceClock_AdviseTime(clock, before, TENTH / 2, (HEVENT)rings, &cookie) == S_OK);
	CHECK(WaitForSingleObject(rings, 5000) == WAIT_OBJECT_0);
	CHECK(SUCCEEDED(IReferenceClock_GetTime(clock, &after)) && after - before >= TENTH / 2);
	CHECK(IReferenceClock_Release(clock) == 0);
	CloseHandle(rings);
	return 0;
}

/* ---- the film ---- */

static IGraphBuilder *graph;
static IMediaControl *control;
static IMediaSeeking *seeking;
static IMediaEventEx *events;
static HWND window;
static LONG told;

static LRESULT CALLBACK handle(HWND self, UINT message, WPARAM first, LPARAM second)
{
	if (message == TOLD)
		++told;
	return message == TOLD ? 0 : DefWindowProcW(self, message, first, second);
}

/* Answers the messages of the window until the film is over. */
static int wait_for_end(void)
{
	const DWORD begun = GetTickCount();
	LONG code;
	MSG message;
	while (IMediaEventEx_WaitForCompletion(events, 20, &code) != S_OK) {
		CHECK(GetTickCount() - begun < 15000);
		while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
			DispatchMessageW(&message);
	}
	CHECK(code == EC_COMPLETE);
	return 0;
}

static int count_graph(ULONG wanted)
{
	IEnumFilters *filters;
	IBaseFilter *one;
	ULONG count = 0;
	CHECK(IGraphBuilder_EnumFilters(graph, &filters) == S_OK);
	while (IEnumFilters_Next(filters, 1, &one, NULL) == S_OK) {
		FILTER_INFO info;
		CHECK(IBaseFilter_QueryFilterInfo(one, &info) == S_OK && info.achName[0] && info.pGraph);
		IFilterGraph_Release(info.pGraph);
		IBaseFilter_Release(one);
		++count;
	}
	IEnumFilters_Release(filters);
	CHECK(count == wanted);
	return 0;
}

/* The test picture has bars from white on the left to blue on the right in its upper part. */
static int check_image(void)
{
	static DWORD room[(sizeof(BITMAPINFOHEADER) + 64 * 48 * 4) / 4];
	const BITMAPINFOHEADER *const header = (const BITMAPINFOHEADER *)room;
	const DWORD *const top = room + sizeof *header / 4 + 47 * 64;
	IBasicVideo2 *picture;
	LONG size = 0, width, height;
	CHECK(IGraphBuilder_QueryInterface(graph, &IID_IBasicVideo2, (void **)&picture) == S_OK);
	CHECK(IBasicVideo2_GetVideoSize(picture, &width, &height) == S_OK && width == 64 && height == 48);
	CHECK(IBasicVideo2_GetCurrentImage(picture, &size, NULL) == S_OK && size == sizeof room);
	CHECK(IBasicVideo2_GetCurrentImage(picture, &size, (LONG *)room) == S_OK);
	CHECK(header->biWidth == 64 && header->biHeight == 48 && header->biBitCount == 32);
	CHECK((top[3] & 0xff) > 0x90 && (top[3] >> 8 & 0xff) > 0x90 && (top[3] >> 16 & 0xff) > 0x90);
	CHECK((top[61] & 0xff) > 0x60 && (top[61] >> 8 & 0xff) < 0x60 && (top[61] >> 16 & 0xff) < 0x60);
	IBasicVideo2_Release(picture);
	return 0;
}

static int place_window(void)
{
	IVideoWindow *shown;
	OAHWND owner;
	LONG left, top, width, height, visible;
	CHECK(IGraphBuilder_QueryInterface(graph, &IID_IVideoWindow, (void **)&shown) == S_OK);
	CHECK(IVideoWindow_put_Owner(shown, (OAHWND)window) == S_OK && IVideoWindow_get_Owner(shown, &owner) == S_OK && owner == (OAHWND)window);
	CHECK(IVideoWindow_put_WindowStyle(shown, WS_CHILD | WS_CLIPSIBLINGS) == S_OK);
	CHECK(IVideoWindow_SetWindowPosition(shown, 5, 6, 128, 96) == S_OK);
	CHECK(IVideoWindow_GetWindowPosition(shown, &left, &top, &width, &height) == S_OK && left == 5 && top == 6 && width == 128 && height == 96);
	CHECK(IVideoWindow_put_Visible(shown, OATRUE) == S_OK && IVideoWindow_get_Visible(shown, &visible) == S_OK && visible == OATRUE);
	IVideoWindow_Release(shown);
	return 0;
}

static int leave_window(void)
{
	IVideoWindow *shown;
	CHECK(IGraphBuilder_QueryInterface(graph, &IID_IVideoWindow, (void **)&shown) == S_OK);
	CHECK(IVideoWindow_put_Visible(shown, OAFALSE) == S_OK && IVideoWindow_put_Owner(shown, 0) == S_OK);
	IVideoWindow_Release(shown);
	return 0;
}

static int open_graph(void)
{
	told = 0;
	CHECK(CoCreateInstance(&CLSID_FilterGraph, NULL, CLSCTX_INPROC_SERVER, &IID_IGraphBuilder, (void **)&graph) == S_OK);
	CHECK(IGraphBuilder_QueryInterface(graph, &IID_IMediaControl, (void **)&control) == S_OK);
	CHECK(IGraphBuilder_QueryInterface(graph, &IID_IMediaSeeking, (void **)&seeking) == S_OK);
	CHECK(IGraphBuilder_QueryInterface(graph, &IID_IMediaEventEx, (void **)&events) == S_OK);
	return 0;
}

static int close_graph(void)
{
	CHECK(IMediaControl_Stop(control) == S_OK);
	IMediaControl_Release(control);
	IMediaSeeking_Release(seeking);
	IMediaEventEx_Release(events);
	CHECK(IGraphBuilder_Release(graph) == 0);
	return 0;
}

static int play(const WCHAR *path)
{
	LONGLONG duration, position = 5 * TENTH;
	LONG_PTR first, second;
	OAFilterState state;
	LONG code;
	DWORD begun, lasted;
	int line;
	if ((line = open_graph()))
		return line;
	CHECK(IGraphBuilder_RenderFile(graph, L"Z:\\nothing\\here.avi", NULL) == VFW_E_NOT_FOUND);
	CHECK(IGraphBuilder_RenderFile(graph, path, NULL) == S_OK);
	if ((line = count_graph(4)) || (line = place_window()))
		return line;
	CHECK(IMediaSeeking_GetDuration(seeking, &duration) == S_OK && duration > 9 * TENTH && duration < 12 * TENTH);
	CHECK(IMediaEventEx_SetNotifyWindow(events, (OAHWND)window, TOLD, 0) == S_OK);
	begun = GetTickCount();
	CHECK(SUCCEEDED(IMediaControl_Run(control)));
	if ((line = wait_for_end()))
		return line;
	lasted = GetTickCount() - begun;
	CHECK(lasted > 800 && lasted < 8000);
	CHECK(IMediaEventEx_GetEvent(events, &code, &first, &second, 1000) == S_OK && code == EC_COMPLETE && first == S_OK);
	CHECK(IMediaEventEx_FreeEventParams(events, code, first, second) == S_OK);
	CHECK(IMediaSeeking_GetCurrentPosition(seeking, &position) == S_OK && position >= 9 * TENTH);
	/* A second run from the middle, held there first. */
	position = 5 * TENTH;
	CHECK(SUCCEEDED(IMediaControl_Pause(control)));
	CHECK(IMediaSeeking_SetPositions(seeking, &position, AM_SEEKING_AbsolutePositioning, NULL, AM_SEEKING_NoPositioning) == S_OK);
	CHECK(IMediaControl_GetState(control, 5000, &state) == S_OK && state == State_Paused);
	CHECK(IMediaSeeking_GetCurrentPosition(seeking, &position) == S_OK && position == 5 * TENTH);
	if ((line = check_image()))
		return line;
	CHECK(SUCCEEDED(IMediaControl_Run(control)));
	if ((line = wait_for_end()))
		return line;
	CHECK(told);
	return (line = leave_window()) ? line : close_graph();
}

/* The renderer that draws in the window of the program itself. */
static int play_windowless(const WCHAR *path)
{
	IBaseFilter *renderer;
	IVMRFilterConfig9 *config;
	IVMRWindowlessControl9 *drawing;
	RECT target = {0, 0, 160, 120}, shown;
	OAFilterState state;
	LONG width, height;
	BYTE *image;
	int line;
	if ((line = open_graph()))
		return line;
	CHECK(CoCreateInstance(&CLSID_VideoMixingRenderer9, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **)&renderer) == S_OK);
	CHECK(IBaseFilter_QueryInterface(renderer, &IID_IVMRWindowlessControl9, (void **)&drawing) == E_NOINTERFACE);
	CHECK(IBaseFilter_QueryInterface(renderer, &IID_IVMRFilterConfig9, (void **)&config) == S_OK);
	CHECK(IVMRFilterConfig9_SetRenderingMode(config, VMR9Mode_Windowless) == S_OK);
	IVMRFilterConfig9_Release(config);
	CHECK(IBaseFilter_QueryInterface(renderer, &IID_IVMRWindowlessControl9, (void **)&drawing) == S_OK);
	CHECK(IVMRWindowlessControl9_SetVideoClippingWindow(drawing, window) == S_OK);
	CHECK(IGraphBuilder_AddFilter(graph, renderer, L"Drawing") == S_OK && IGraphBuilder_RenderFile(graph, path, NULL) == S_OK);
	if ((line = count_graph(4)))
		return line;
	CHECK(IVMRWindowlessControl9_GetNativeVideoSize(drawing, &width, &height, NULL, NULL) == S_OK && width == 64 && height == 48);
	CHECK(IVMRWindowlessControl9_SetVideoPosition(drawing, NULL, &target) == S_OK);
	CHECK(IVMRWindowlessControl9_GetVideoPosition(drawing, NULL, &shown) == S_OK && EqualRect(&shown, &target));
	CHECK(SUCCEEDED(IMediaControl_Pause(control)) && IMediaControl_GetState(control, 5000, &state) == S_OK && state == State_Paused);
	CHECK(IVMRWindowlessControl9_GetCurrentImage(drawing, &image) == S_OK);
	CHECK(((const BITMAPINFOHEADER *)image)->biWidth == 64);
	CoTaskMemFree(image);
	CHECK(SUCCEEDED(IMediaControl_Run(control)));
	if ((line = wait_for_end()))
		return line;
	IVMRWindowlessControl9_Release(drawing);
	IBaseFilter_Release(renderer);
	return close_graph();
}

static const WCHAR *last_word(void)
{
	const WCHAR *const line = GetCommandLineW();
	const WCHAR *at = line + lstrlenW(line);
	while (at > line && at[-1] != L' ')
		--at;
	return at;
}

int raven_entry(void)
{
	const WNDCLASSW class = {.lpfnWndProc = handle, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"Film"};
	int line;
	CHECK(SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED)) && RegisterClassW(&class));
	CHECK((window = CreateWindowExW(0, L"Film", L"Film", WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, 240, 200, NULL, NULL, class.hInstance, NULL)));
	if ((line = check_devices()) || (line = check_mapper()) || (line = check_clock()) || (line = play(last_word())) || (line = play_windowless(last_word())))
		return line;
	DestroyWindow(window);
	return 0;
}
