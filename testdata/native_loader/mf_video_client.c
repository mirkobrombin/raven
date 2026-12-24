/* A film of one second, 64x48 at 10 pictures a second with mono sound, whose path is the last word of the command line, played by the media
 * session of mf.dll in a window through the video renderer of evr.dll. What the window shows is compared with the picture that the renderer
 * says it shows. The exit code is the line of the first check that failed. */
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <cguid.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <evr.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

enum { TENTH = 1000000 };

static IMFMediaSession *session;
static HWND window;

static int add_branch(IMFTopology *topology, IMFMediaSource *source, IMFPresentationDescriptor *presentation, IMFStreamDescriptor *stream, IMFActivate *sink)
{
	IMFTopologyNode *from, *to;
	CHECK(MFCreateTopologyNode(MF_TOPOLOGY_SOURCESTREAM_NODE, &from) == S_OK && MFCreateTopologyNode(MF_TOPOLOGY_OUTPUT_NODE, &to) == S_OK);
	CHECK(IMFTopologyNode_SetUnknown(from, &MF_TOPONODE_SOURCE, (IUnknown *)source) == S_OK);
	CHECK(IMFTopologyNode_SetUnknown(from, &MF_TOPONODE_PRESENTATION_DESCRIPTOR, (IUnknown *)presentation) == S_OK);
	CHECK(IMFTopologyNode_SetUnknown(from, &MF_TOPONODE_STREAM_DESCRIPTOR, (IUnknown *)stream) == S_OK);
	CHECK(IMFTopologyNode_SetObject(to, (IUnknown *)sink) == S_OK);
	CHECK(IMFTopology_AddNode(topology, from) == S_OK && IMFTopology_AddNode(topology, to) == S_OK);
	CHECK(IMFTopologyNode_ConnectOutput(from, 0, to, 0) == S_OK);
	IMFTopologyNode_Release(from);
	IMFTopologyNode_Release(to);
	return 0;
}

static int build(IMFMediaSource *source, IMFTopology **out)
{
	IMFPresentationDescriptor *presentation;
	DWORD index;
	int line;
	CHECK(MFCreateTopology(out) == S_OK);
	CHECK(IMFMediaSource_CreatePresentationDescriptor(source, &presentation) == S_OK);
	for (index = 0; index < 2; ++index) {
		IMFStreamDescriptor *stream;
		IMFMediaTypeHandler *handler;
		IMFActivate *sink;
		WINBOOL selected;
		GUID major;
		CHECK(IMFPresentationDescriptor_GetStreamDescriptorByIndex(presentation, index, &selected, &stream) == S_OK);
		CHECK(IMFStreamDescriptor_GetMediaTypeHandler(stream, &handler) == S_OK);
		CHECK(IMFMediaTypeHandler_GetMajorType(handler, &major) == S_OK);
		IMFMediaTypeHandler_Release(handler);
		if (IsEqualGUID(&major, &MFMediaType_Audio))
			CHECK(MFCreateAudioRendererActivate(&sink) == S_OK);
		else
			CHECK(MFCreateVideoRendererActivate(window, &sink) == S_OK);
		if ((line = add_branch(*out, source, presentation, stream, sink)))
			return line;
		IMFActivate_Release(sink);
		IMFStreamDescriptor_Release(stream);
	}
	IMFPresentationDescriptor_Release(presentation);
	return 0;
}

/* Waits for an event of the session; anything that failed ends the wait. */
static HRESULT wait_for(MediaEventType wanted, UINT32 wanted_state)
{
	for (;;) {
		IMFMediaEvent *event;
		MediaEventType type = MEUnknown;
		HRESULT status = S_OK, got = IMFMediaSession_GetEvent(session, 0, &event);
		UINT32 state = 0;
		if (FAILED(got))
			return got;
		IMFMediaEvent_GetType(event, &type);
		IMFMediaEvent_GetStatus(event, &status);
		IMFMediaEvent_GetUINT32(event, &MF_EVENT_TOPOLOGY_STATUS, &state);
		IMFMediaEvent_Release(event);
		if (FAILED(status) || (type == wanted && state == wanted_state))
			return status;
	}
}

static int apart(int left, int right) { return left > right ? left - right : right - left; }

/* The colour of the window at a point, and that of the picture shown at a point of its own, which counts from the top. */
static BOOL alike(COLORREF pixel, const BYTE *image, int x, int y)
{
	const BYTE *const colours = image + ((47 - y) * 64 + x) * 4;
	return apart(GetRValue(pixel), colours[2]) <= 40 && apart(GetGValue(pixel), colours[1]) <= 40 && apart(GetBValue(pixel), colours[0]) <= 40;
}

static int check_window(IMFVideoDisplayControl *control)
{
	BITMAPINFOHEADER header;
	RECT target = {0, 0, 256, 96};
	MFVideoNormalizedRect part;
	SIZE size, aspect;
	LONGLONG time;
	DWORD length;
	BYTE *image;
	HDC dc;
	CHECK(IMFVideoDisplayControl_GetNativeVideoSize(control, &size, &aspect) == S_OK);
	CHECK(size.cx == 64 && size.cy == 48 && aspect.cx == 4 && aspect.cy == 3);
	header.biSize = sizeof header;
	CHECK(IMFVideoDisplayControl_GetCurrentImage(control, &header, &image, &length, &time) == S_OK);
	CHECK(length == 64 * 48 * 4 && header.biWidth == 64 && header.biHeight == 48 && time == 9 * TENTH);
	/* Twice the size, with a border on both sides. */
	CHECK(IMFVideoDisplayControl_SetBorderColor(control, RGB(255, 0, 200)) == S_OK);
	CHECK(IMFVideoDisplayControl_SetVideoPosition(control, NULL, &target) == S_OK);
	CHECK(IMFVideoDisplayControl_GetVideoPosition(control, &part, &target) == S_OK && target.right == 256 && part.right == 1);
	CHECK(IMFVideoDisplayControl_RepaintVideo(control) == S_OK);
	CHECK((dc = GetDC(window)));
	CHECK(GetPixel(dc, 10, 48) == RGB(255, 0, 200) && GetPixel(dc, 250, 48) == RGB(255, 0, 200));
	CHECK(alike(GetPixel(dc, 64 + 64, 48), image, 32, 24) && alike(GetPixel(dc, 64 + 17, 21), image, 8, 10));
	/* Without a border, over everything. */
	CHECK(IMFVideoDisplayControl_SetAspectRatioMode(control, MFVideoARMode_None) == S_OK && IMFVideoDisplayControl_RepaintVideo(control) == S_OK);
	CHECK(GetPixel(dc, 10, 48) != RGB(255, 0, 200) && alike(GetPixel(dc, 130, 48), image, 32, 24));
	ReleaseDC(window, dc);
	CoTaskMemFree(image);
	return 0;
}

static LRESULT CALLBACK on_message(HWND target, UINT message, WPARAM first, LPARAM second) { return DefWindowProcW(target, message, first, second); }

int raven_entry(void)
{
	const WCHAR *line = GetCommandLineW(), *path = line;
	WNDCLASSW kind = {.lpfnWndProc = on_message, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"RavenVideo"};
	IMFVideoDisplayControl *control;
	IMFSourceResolver *resolver;
	IMFMediaSource *source;
	IMFTopology *topology;
	MF_OBJECT_TYPE made;
	PROPVARIANT position;
	int failed;
	for (; *line; ++line)
		if (*line == L' ')
			path = line + 1;
	CHECK(SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED)) && MFStartup(MF_VERSION, MFSTARTUP_FULL) == S_OK);
	CHECK(RegisterClassW(&kind) && (window = CreateWindowW(kind.lpszClassName, L"", WS_POPUP | WS_VISIBLE, 0, 0, 256, 96, NULL, NULL, kind.hInstance, NULL)));
	CHECK(MFCreateSourceResolver(&resolver) == S_OK);
	CHECK(IMFSourceResolver_CreateObjectFromURL(resolver, path, MF_RESOLUTION_MEDIASOURCE, NULL, &made, (IUnknown **)&source) == S_OK);
	IMFSourceResolver_Release(resolver);
	CHECK(MFCreateMediaSession(NULL, &session) == S_OK);
	if ((failed = build(source, &topology)))
		return failed;
	CHECK(IMFMediaSession_SetTopology(session, 0, topology) == S_OK);
	IMFTopology_Release(topology);
	CHECK(wait_for(MESessionTopologyStatus, MF_TOPOSTATUS_READY) == S_OK);
	CHECK(MFGetService((IUnknown *)session, &MR_VIDEO_RENDER_SERVICE, &IID_IMFVideoDisplayControl, (void **)&control) == S_OK);
	position.vt = VT_EMPTY;
	CHECK(IMFMediaSession_Start(session, &GUID_NULL, &position) == S_OK && wait_for(MESessionStarted, 0) == S_OK);
	CHECK(wait_for(MESessionEnded, 0) == S_OK);
	if ((failed = check_window(control)))
		return failed;
	/* Once more from the middle. */
	position.vt = VT_I8;
	position.hVal.QuadPart = 5 * TENTH;
	CHECK(IMFMediaSession_Start(session, NULL, &position) == S_OK && wait_for(MESessionStarted, 0) == S_OK);
	CHECK(wait_for(MESessionEnded, 0) == S_OK);
	IMFVideoDisplayControl_Release(control);
	CHECK(IMFMediaSession_Close(session) == S_OK && wait_for(MESessionClosed, 0) == S_OK);
	CHECK(IMFMediaSource_Shutdown(source) == S_OK && IMFMediaSession_Shutdown(session) == S_OK);
	IMFMediaSource_Release(source);
	IMFMediaSession_Release(session);
	DestroyWindow(window);
	CHECK(MFShutdown() == S_OK);
	return 0;
}
