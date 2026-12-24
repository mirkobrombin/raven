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
