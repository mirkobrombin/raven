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
