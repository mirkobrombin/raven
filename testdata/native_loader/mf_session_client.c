/* A film of one second, 64x48 at 10 pictures a second with mono sound, whose path is the last word of the command line, played by the media
 * session of mf.dll: its pictures go to a sample grabber and its sound to the audio renderer. It is paused, played to its end and played
 * again from the middle. The exit code is the line of the first check that failed. */
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <cguid.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

enum { TENTH = 1000000, PICTURE = 64 * 48 * 4, CROWD = 50 };

static IMFMediaSession *session;
static IMFPresentationClock *shown;
static volatile LONG pictures, wrong, early, starts;
static LONGLONG first_time, last_time;
static volatile LONG visits, late;
static HANDLE visited, go, paused;

/* ---- the program's end of the grabber ---- */

static HRESULT WINAPI query(IMFSampleGrabberSinkCallback *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IMFClockStateSink) || IsEqualGUID(iid, &IID_IMFSampleGrabberSinkCallback) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI reference(IMFSampleGrabberSinkCallback *self) { return 2; }
static ULONG WINAPI release(IMFSampleGrabberSinkCallback *self) { return 1; }

static HRESULT WINAPI on_start(IMFSampleGrabberSinkCallback *self, MFTIME moment, LONGLONG offset)
{
	InterlockedIncrement(&starts);
	return S_OK;
}

static HRESULT WINAPI on_change(IMFSampleGrabberSinkCallback *self, MFTIME moment) { return S_OK; }
static HRESULT WINAPI on_pause(IMFSampleGrabberSinkCallback *self, MFTIME moment)
{
	if (paused)
		SetEvent(paused);
	return S_OK;
}

static HRESULT WINAPI on_rate(IMFSampleGrabberSinkCallback *self, MFTIME moment, float rate) { return S_OK; }
static HRESULT WINAPI on_clock(IMFSampleGrabberSinkCallback *self, IMFPresentationClock *clock) { return S_OK; }

static HRESULT WINAPI on_sample(IMFSampleGrabberSinkCallback *self, REFGUID major, DWORD flags, LONGLONG time, LONGLONG duration, const BYTE *bytes, DWORD size)
{
	MFTIME now;
	if (size != PICTURE || !IsEqualGUID(major, &MFMediaType_Video))
		InterlockedIncrement(&wrong);
	if (SUCCEEDED(IMFPresentationClock_GetTime(shown, &now)) && now < time)
		InterlockedIncrement(&early);
	if (!pictures)
		first_time = time;
	last_time = time;
	InterlockedIncrement(&pictures);
	return S_OK;
}

static HRESULT WINAPI on_shutdown(IMFSampleGrabberSinkCallback *self) { return S_OK; }

static IMFSampleGrabberSinkCallbackVtbl grabber_table = {
	query, reference, release, on_start, on_change, on_pause, on_change, on_rate, on_clock, on_sample, on_shutdown
};
static IMFSampleGrabberSinkCallback grabber = {&grabber_table};

/* ---- a crowd at the session's door ---- */

/* Announced as a stream of the source, it is asked what it is on the thread of the session. It holds that thread the first time until the
 * pause was asked for, and the second time until the sinks hear of it, which they do on another thread. */
static HRESULT WINAPI visitor_query(IUnknown *self, REFIID iid, void **out)
{
	LONG visit;
	*out = NULL;
	if (!IsEqualGUID(iid, &IID_IMFMediaStream))
		return E_NOINTERFACE;
	visit = InterlockedIncrement(&visits);
	if (visit == 1) {
		SetEvent(visited);
		WaitForSingleObject(go, 10000);
	} else if (visit == 2)
		late = WaitForSingleObject(paused, 10000) != WAIT_OBJECT_0;
	return E_NOINTERFACE;
}

static ULONG WINAPI visitor_reference(IUnknown *self) { return 2; }
static ULONG WINAPI visitor_release(IUnknown *self) { return 1; }
static IUnknownVtbl visitor_table = {visitor_query, visitor_reference, visitor_release};
static IUnknown visitor = {&visitor_table};

/* ---- the topology ---- */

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

static int make_grabber(IMFActivate **out)
{
	IMFMediaType *type;
	CHECK(MFCreateMediaType(&type) == S_OK);
	IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
	IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, &MFVideoFormat_RGB32);
	CHECK(MFCreateSampleGrabberSinkActivate(type, &grabber, out) == S_OK);
	IMFMediaType_Release(type);
	return 0;
}

static int build(IMFMediaSource *source, IMFTopology **out)
{
	IMFPresentationDescriptor *presentation;
	DWORD count, index;
	int line;
	CHECK(MFCreateTopology(out) == S_OK);
	CHECK(IMFMediaSource_CreatePresentationDescriptor(source, &presentation) == S_OK);
	CHECK(IMFPresentationDescriptor_GetStreamDescriptorCount(presentation, &count) == S_OK && count == 2);
	for (index = 0; index < count; ++index) {
		IMFStreamDescriptor *stream;
		IMFMediaTypeHandler *handler;
		IMFActivate *sink;
		WINBOOL selected;
		GUID major;
		CHECK(IMFPresentationDescriptor_GetStreamDescriptorByIndex(presentation, index, &selected, &stream) == S_OK && selected);
		CHECK(IMFStreamDescriptor_GetMediaTypeHandler(stream, &handler) == S_OK);
		CHECK(IMFMediaTypeHandler_GetMajorType(handler, &major) == S_OK);
		IMFMediaTypeHandler_Release(handler);
		if (IsEqualGUID(&major, &MFMediaType_Audio))
			CHECK(MFCreateAudioRendererActivate(&sink) == S_OK);
		else if ((line = make_grabber(&sink)))
			return line;
		if ((line = add_branch(*out, source, presentation, stream, sink)))
			return line;
		IMFActivate_Release(sink);
		IMFStreamDescriptor_Release(stream);
	}
	IMFPresentationDescriptor_Release(presentation);
	return 0;
}

/* ---- playing ---- */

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

static int check_playing(void)
{
	IMFSimpleAudioVolume *volume;
	PROPVARIANT position;
	MFTIME time, later;
	position.vt = VT_EMPTY;
	CHECK(IMFMediaSession_Pause(session) == S_OK && wait_for(MESessionPaused, 0) == MF_E_SESSION_PAUSEWHILESTOPPED);
	CHECK(MFGetService((IUnknown *)session, &MR_POLICY_VOLUME_SERVICE, &IID_IMFSimpleAudioVolume, (void **)&volume) == S_OK);
	CHECK(IMFSimpleAudioVolume_SetMasterVolume(volume, 0.25f) == S_OK);
	IMFSimpleAudioVolume_Release(volume);
	CHECK(IMFMediaSession_Start(session, &GUID_NULL, &position) == S_OK && wait_for(MESessionStarted, 0) == S_OK);
	CHECK(starts == 1);
	/* Paused in the middle, the time stands. */
	Sleep(300);
	CHECK(IMFMediaSession_Pause(session) == S_OK && wait_for(MESessionPaused, 0) == S_OK);
	CHECK(IMFPresentationClock_GetTime(shown, &time) == S_OK && time > 0 && time < 10 * TENTH);
	Sleep(200);
	CHECK(IMFPresentationClock_GetTime(shown, &later) == S_OK && later == time);
	CHECK(IMFMediaSession_Start(session, &GUID_NULL, &position) == S_OK && wait_for(MESessionStarted, 0) == S_OK);
	CHECK(wait_for(MESessionEnded, 0) == S_OK);
	CHECK(pictures == 10 && !wrong && !early && first_time == 0 && last_time == 9 * TENTH);
	return 0;
}

/* A pause does not wait for the events that came before it. */
static int check_crowd(IMFMediaSource *source)
{
	PROPVARIANT position, guest;
	int index;
	CHECK((visited = CreateEventW(NULL, FALSE, FALSE, NULL)) && (go = CreateEventW(NULL, FALSE, FALSE, NULL)));
	CHECK((paused = CreateEventW(NULL, TRUE, FALSE, NULL)));
	position.vt = VT_I8;
	position.hVal.QuadPart = 0;
	CHECK(IMFMediaSession_Start(session, NULL, &position) == S_OK && wait_for(MESessionStarted, 0) == S_OK);
	guest.vt = VT_UNKNOWN;
	guest.punkVal = &visitor;
	for (index = 0; index < CROWD; ++index)
		CHECK(IMFMediaSource_QueueEvent(source, MEUpdatedStream, &GUID_NULL, S_OK, &guest) == S_OK);
	CHECK(WaitForSingleObject(visited, 10000) == WAIT_OBJECT_0);
	CHECK(IMFMediaSession_Pause(session) == S_OK);
	Sleep(200);
	SetEvent(go);
	CHECK(wait_for(MESessionPaused, 0) == S_OK);
	CHECK(!late && visits == CROWD);
	CHECK(IMFMediaSession_Stop(session) == S_OK && wait_for(MESessionStopped, 0) == S_OK);
	return 0;
}

static int check_moving(void)
{
	PROPVARIANT position;
	pictures = 0;
	position.vt = VT_I8;
	position.hVal.QuadPart = 5 * TENTH;
	CHECK(IMFMediaSession_Start(session, NULL, &position) == S_OK && wait_for(MESessionStarted, 0) == S_OK);
	/* And back again while it runs. */
	position.hVal.QuadPart = 2 * TENTH;
	CHECK(IMFMediaSession_Start(session, NULL, &position) == S_OK && wait_for(MESessionStarted, 0) == S_OK);
	pictures = 0;
	CHECK(wait_for(MESessionEnded, 0) == S_OK);
	CHECK(pictures >= 7 && pictures <= 9 && !wrong && !early && last_time == 9 * TENTH);
	return 0;
}

int raven_entry(void)
{
	const WCHAR *line = GetCommandLineW(), *path = line;
	IMFSourceResolver *resolver;
	IMFMediaSource *source;
	IMFTopology *topology, *full;
	IMFClock *clock;
	MF_OBJECT_TYPE kind;
	int failed;
	for (; *line; ++line)
		if (*line == L' ')
			path = line + 1;
	CHECK(SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED)) && MFStartup(MF_VERSION, MFSTARTUP_FULL) == S_OK);
	CHECK(MFCreateSourceResolver(&resolver) == S_OK);
	CHECK(IMFSourceResolver_CreateObjectFromURL(resolver, path, MF_RESOLUTION_MEDIASOURCE, NULL, &kind, (IUnknown **)&source) == S_OK);
	IMFSourceResolver_Release(resolver);
	CHECK(MFCreateMediaSession(NULL, &session) == S_OK);
	CHECK(IMFMediaSession_GetClock(session, &clock) == S_OK);
	CHECK(IMFClock_QueryInterface(clock, &IID_IMFPresentationClock, (void **)&shown) == S_OK);
	IMFClock_Release(clock);
	if ((failed = build(source, &topology)))
		return failed;
	CHECK(IMFMediaSession_SetTopology(session, 0, topology) == S_OK);
	IMFTopology_Release(topology);
	CHECK(wait_for(MESessionTopologyStatus, MF_TOPOSTATUS_READY) == S_OK);
	CHECK(IMFMediaSession_GetFullTopology(session, MFSESSION_GETFULLTOPOLOGY_CURRENT, 0, &full) == S_OK);
	IMFTopology_Release(full);
	if ((failed = check_playing()) || (failed = check_moving()) || (failed = check_crowd(source)))
		return failed;
	CHECK(IMFMediaSession_Close(session) == S_OK && wait_for(MESessionClosed, 0) == S_OK);
	CHECK(IMFMediaSource_Shutdown(source) == S_OK && IMFMediaSession_Shutdown(session) == S_OK);
	IMFMediaSource_Release(source);
	IMFPresentationClock_Release(shown);
	IMFMediaSession_Release(session);
	CHECK(MFShutdown() == S_OK);
	return 0;
}
