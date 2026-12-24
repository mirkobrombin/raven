/* The pictures of a film of one second, 64x48 at 10 pictures a second, whose path is the last word of the command line, taken out of a filter
 * graph by the sample grabber of qedit.dll. The exit code is the line of the first check that failed. */
#define INITGUID
#define COBJMACROS
#define NO_DSHOW_STRSAFE
#include <windows.h>
#include <dshow.h>
#include <qedit.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

enum { TENTH = 1000000, BYTES = 64 * 48 * 3 };

DEFINE_GUID(CLSID_NullRenderer, 0xc1f400a4, 0x3f08, 0x11d3, 0x9f, 0x0b, 0x00, 0x60, 0x08, 0x03, 0x9e, 0x37);

/* ---- what hears of the pictures ---- */

static LONG pictures, wrong;
static double last_time;

static HRESULT WINAPI heard_query(ISampleGrabberCB *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_ISampleGrabberCB) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI heard_reference(ISampleGrabberCB *self) { return (void)self, 2; }

static HRESULT WINAPI heard_sample(ISampleGrabberCB *self, double time, IMediaSample *sample)
{
	(void)self, (void)time;
	wrong += IMediaSample_GetActualDataLength(sample) != BYTES;
	++pictures;
	return S_OK;
}

/* White is on the left and blue on the right of the upper lines, which come last. */
static HRESULT WINAPI heard_buffer(ISampleGrabberCB *self, double time, BYTE *bytes, LONG size)
{
	const BYTE *const top = bytes + 47 * 64 * 3;
	(void)self;
	wrong += size != BYTES || top[9] < 0x90 || top[11] < 0x90 || top[61 * 3] < 0x60 || top[61 * 3 + 2] > 0x60 || (pictures && time <= last_time);
	last_time = time;
	++pictures;
	return S_OK;
}

static ISampleGrabberCBVtbl heard_table = {heard_query, heard_reference, heard_reference, heard_sample, heard_buffer};
static ISampleGrabberCB heard = {&heard_table};

/* ---- the graph ---- */

static IGraphBuilder *graph;
static IBaseFilter *filter;
static ISampleGrabber *grabber;

static IPin *pin_of(IBaseFilter *of, PIN_DIRECTION wanted)
{
	IEnumPins *pins;
	IPin *pin;
	if (IBaseFilter_EnumPins(of, &pins) != S_OK)
		return NULL;
	while (IEnumPins_Next(pins, 1, &pin, NULL) == S_OK) {
		PIN_DIRECTION direction;
		IPin_QueryDirection(pin, &direction);
		if (direction == wanted)
			break;
		IPin_Release(pin);
		pin = NULL;
	}
	IEnumPins_Release(pins);
	return pin;
}

static int build(const WCHAR *path)
{
	const AM_MEDIA_TYPE wanted = {.majortype = MEDIATYPE_Video, .subtype = MEDIASUBTYPE_RGB24, .formattype = FORMAT_VideoInfo};
	IBaseFilter *source, *nothing;
	IPin *from, *to;
	IMediaFilter *whole;
	AM_MEDIA_TYPE type;
	CHECK(CoCreateInstance(&CLSID_FilterGraph, NULL, CLSCTX_INPROC_SERVER, &IID_IGraphBuilder, (void **)&graph) == S_OK);
	CHECK(CoCreateInstance(&CLSID_SampleGrabber, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **)&filter) == S_OK);
	CHECK(CoCreateInstance(&CLSID_NullRenderer, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **)&nothing) == S_OK);
	CHECK(IBaseFilter_QueryInterface(filter, &IID_ISampleGrabber, (void **)&grabber) == S_OK);
	CHECK(ISampleGrabber_SetMediaType(grabber, &wanted) == S_OK && ISampleGrabber_SetBufferSamples(grabber, TRUE) == S_OK);
	CHECK(IGraphBuilder_AddFilter(graph, filter, L"Grabber") == S_OK && IGraphBuilder_AddFilter(graph, nothing, L"Nothing") == S_OK);
	CHECK(IGraphBuilder_AddSourceFilter(graph, path, L"Film", &source) == S_OK);
	CHECK((from = pin_of(source, PINDIR_OUTPUT)) && (to = pin_of(filter, PINDIR_INPUT)));
	CHECK(SUCCEEDED(IGraphBuilder_Connect(graph, from, to)));
	IPin_Release(from);
	IPin_Release(to);
	CHECK((from = pin_of(filter, PINDIR_OUTPUT)) && (to = pin_of(nothing, PINDIR_INPUT)));
	CHECK(SUCCEEDED(IGraphBuilder_Connect(graph, from, to)));
	IPin_Release(from);
	IPin_Release(to);
	CHECK(ISampleGrabber_GetConnectedMediaType(grabber, &type) == S_OK && IsEqualGUID(&type.subtype, &MEDIASUBTYPE_RGB24));
	CHECK(((const VIDEOINFOHEADER *)type.pbFormat)->bmiHeader.biWidth == 64 && ((const VIDEOINFOHEADER *)type.pbFormat)->bmiHeader.biHeight == 48);
	CoTaskMemFree(type.pbFormat);
	/* Without a clock the pictures come as fast as they are decoded. */
	CHECK(IGraphBuilder_QueryInterface(graph, &IID_IMediaFilter, (void **)&whole) == S_OK && IMediaFilter_SetSyncSource(whole, NULL) == S_OK);
	IMediaFilter_Release(whole);
	IBaseFilter_Release(source);
	IBaseFilter_Release(nothing);
	return 0;
}

static int run(LONGLONG from)
{
	IMediaControl *control;
	IMediaSeeking *seeking;
	IMediaEvent *events;
	LONG code;
	pictures = wrong = 0;
	CHECK(IGraphBuilder_QueryInterface(graph, &IID_IMediaControl, (void **)&control) == S_OK);
	CHECK(IGraphBuilder_QueryInterface(graph, &IID_IMediaSeeking, (void **)&seeking) == S_OK);
	CHECK(IGraphBuilder_QueryInterface(graph, &IID_IMediaEvent, (void **)&events) == S_OK);
	CHECK(IMediaSeeking_SetPositions(seeking, &from, AM_SEEKING_AbsolutePositioning, NULL, AM_SEEKING_NoPositioning) == S_OK);
	CHECK(SUCCEEDED(IMediaControl_Run(control)));
	CHECK(IMediaEvent_WaitForCompletion(events, 20000, &code) == S_OK && code == EC_COMPLETE);
	CHECK(IMediaControl_Stop(control) == S_OK && !wrong);
	IMediaControl_Release(control);
	IMediaSeeking_Release(seeking);
	IMediaEvent_Release(events);
	return 0;
}

/* ---- the detector ---- */

static int look_into(const WCHAR *path)
{
	static LONG room[(sizeof(BITMAPINFOHEADER) + 32 * 24 * 3) / 4];
	const BYTE *const top = (const BYTE *)room + sizeof(BITMAPINFOHEADER) + 23 * 32 * 3;
	const BSTR name = SysAllocString(path);
	IMediaDet *detector;
	BSTR given;
	GUID kind;
	double number;
	LONG count, index, size = 0;
	CHECK(CoCreateInstance(&CLSID_MediaDet, NULL, CLSCTX_INPROC_SERVER, &IID_IMediaDet, (void **)&detector) == S_OK);
	CHECK(IMediaDet_get_Filename(detector, &given) == S_FALSE && !given);
	CHECK(IMediaDet_put_Filename(detector, name) == S_OK);
	CHECK(IMediaDet_get_Filename(detector, &given) == S_OK && !lstrcmpW(given, path));
	SysFreeString(given);
	CHECK(IMediaDet_get_OutputStreams(detector, &count) == S_OK && count == 2);
	for (index = 0; index < count; ++index) {
		CHECK(IMediaDet_put_CurrentStream(detector, index) == S_OK && IMediaDet_get_StreamType(detector, &kind) == S_OK);
		if (IsEqualGUID(&kind, &MEDIATYPE_Video))
			break;
	}
	CHECK(index < count && IMediaDet_put_CurrentStream(detector, 2) == E_INVALIDARG);
	CHECK(IMediaDet_get_StreamLength(detector, &number) == S_OK && number > 0.9 && number < 1.2);
	CHECK(IMediaDet_get_FrameRate(detector, &number) == S_OK && number > 9.9 && number < 10.1);
	CHECK(IMediaDet_GetBitmapBits(detector, 0.5, &size, NULL, 32, 24) == S_OK && size == sizeof room);
	CHECK(IMediaDet_GetBitmapBits(detector, 0.5, NULL, (char *)room, 32, 24) == S_OK);
	CHECK(((const BITMAPINFOHEADER *)room)->biWidth == 32 && ((const BITMAPINFOHEADER *)room)->biBitCount == 24);
	CHECK(top[3] > 0x90 && top[5] > 0x90 && top[30 * 3] > 0x60 && top[30 * 3 + 2] < 0x60);
	CHECK(IMediaDet_Release(detector) == 0);
	SysFreeString(name);
	return 0;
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
	static BYTE picture[BYTES];
	LONG size = 0;
	int line;
	CHECK(SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED)));
	if ((line = build(last_word())))
		return line;
	CHECK(ISampleGrabber_GetCurrentBuffer(grabber, &size, NULL) == VFW_E_WRONG_STATE);
	CHECK(ISampleGrabber_SetCallback(grabber, &heard, 1) == S_OK);
	if ((line = run(0)))
		return line;
	CHECK(pictures == 10 && last_time > 0.85 && last_time < 0.95);
	CHECK(ISampleGrabber_GetCurrentBuffer(grabber, &size, NULL) == S_OK && size == BYTES);
	CHECK(ISampleGrabber_GetCurrentBuffer(grabber, &size, (LONG *)picture) == S_OK);
	/* The second half, whose first picture is not a key picture of the film. */
	if ((line = run(5 * TENTH)))
		return line;
	CHECK(pictures == 5 && last_time > 0.85 && last_time < 0.95);
	CHECK(ISampleGrabber_SetCallback(grabber, &heard, 0) == S_OK && ISampleGrabber_SetOneShot(grabber, TRUE) == S_OK);
	if ((line = run(0)))
		return line;
	CHECK(pictures == 1);
	CHECK(ISampleGrabber_SetCallback(grabber, NULL, 0) == S_OK);
	ISampleGrabber_Release(grabber);
	CHECK(IGraphBuilder_Release(graph) == 0);
	CHECK(IBaseFilter_Release(filter) == 0);
	return look_into(last_word());
}
