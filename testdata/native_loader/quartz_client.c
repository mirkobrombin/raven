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
