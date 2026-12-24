/* The presentation clock: the time it shows as it starts, pauses, changes its rate and stops, what its sinks hear, and its timers. */
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>

#define CHECK(condition) do { if (!(condition)) ExitProcess(__LINE__); } while (0)
#define SECOND 10000000ll
#ifndef PRESENTATION_CURRENT_POSITION
#define PRESENTATION_CURRENT_POSITION 0x7fffffffffffffffll
#endif

static HANDLE heard, rung;
static char told[16];
static LONG count, rings;
static HRESULT rung_status;

static HRESULT WINAPI sink_query(IMFClockStateSink *self, REFIID iid, void **out) { *out = self; return S_OK; }
static ULONG WINAPI sink_reference(IMFClockStateSink *self) { return 2; }
static HRESULT tell(char what)
{
	told[count++] = what;
	SetEvent(heard);
	return S_OK;
}
static HRESULT WINAPI sink_start(IMFClockStateSink *self, MFTIME moment, LONGLONG offset) { return tell(offset == 5 * SECOND ? 'S' : 's'); }
static HRESULT WINAPI sink_stop(IMFClockStateSink *self, MFTIME moment) { return tell('x'); }
static HRESULT WINAPI sink_pause(IMFClockStateSink *self, MFTIME moment) { return tell('p'); }
static HRESULT WINAPI sink_restart(IMFClockStateSink *self, MFTIME moment) { return tell('r'); }
static HRESULT WINAPI sink_rate(IMFClockStateSink *self, MFTIME moment, float rate) { return tell(rate == 2 ? '2' : '?'); }
static IMFClockStateSinkVtbl sink_table = {sink_query, sink_reference, sink_reference, sink_start, sink_stop, sink_pause, sink_restart, sink_rate};
static IMFClockStateSink sink = {&sink_table};

static HRESULT WINAPI ring_query(IMFAsyncCallback *self, REFIID iid, void **out) { *out = self; return S_OK; }
static ULONG WINAPI ring_reference(IMFAsyncCallback *self) { return 2; }
static HRESULT WINAPI ring_parameters(IMFAsyncCallback *self, DWORD *flags, DWORD *queue) { return E_NOTIMPL; }
static HRESULT WINAPI ring_invoke(IMFAsyncCallback *self, IMFAsyncResult *result)
{
	rung_status = IMFAsyncResult_GetStatus(result);
	InterlockedIncrement(&rings);
	SetEvent(rung);
	return S_OK;
}
static IMFAsyncCallbackVtbl ring_table = {ring_query, ring_reference, ring_reference, ring_parameters, ring_invoke};
static IMFAsyncCallback ring = {&ring_table};

static BOOL hears(char what)
{
	return !WaitForSingleObject(heard, 3000) && told[count - 1] == what;
}

static void check_clock(IMFPresentationClock *clock)
{
	IMFRateControl *control;
	MFCLOCK_STATE state;
	MFTIME time, later;
	float rate;

	CHECK(IMFPresentationClock_AddClockStateSink(clock, &sink) == S_OK && IMFPresentationClock_AddClockStateSink(clock, &sink) == E_INVALIDARG);
	CHECK(IMFPresentationClock_Pause(clock) == MF_E_INVALIDREQUEST);
	CHECK(IMFPresentationClock_Start(clock, 5 * SECOND) == S_OK && hears('S'));
	CHECK(IMFPresentationClock_GetState(clock, 0, &state) == S_OK && state == MFCLOCK_STATE_RUNNING);
	CHECK(IMFPresentationClock_GetTime(clock, &time) == S_OK && time >= 5 * SECOND && time < 9 * SECOND);
	Sleep(50);
	CHECK(IMFPresentationClock_GetTime(clock, &later) == S_OK && later - time >= SECOND / 25);
	CHECK(IMFPresentationClock_Pause(clock) == S_OK && hears('p') && IMFPresentationClock_Pause(clock) == MF_E_CLOCK_STATE_ALREADY_SET);
	CHECK(IMFPresentationClock_GetTime(clock, &time) == S_OK && time >= later);
	Sleep(30);
	CHECK(IMFPresentationClock_GetTime(clock, &later) == S_OK && later == time);
	CHECK(IMFPresentationClock_Start(clock, PRESENTATION_CURRENT_POSITION) == S_OK && hears('r'));
	CHECK(IMFPresentationClock_GetTime(clock, &later) == S_OK && later >= time && later < time + 3 * SECOND);
	CHECK(IMFPresentationClock_QueryInterface(clock, &IID_IMFRateControl, (void **)&control) == S_OK);
	CHECK(IMFRateControl_SetRate(control, FALSE, 0) == MF_E_UNSUPPORTED_RATE && IMFRateControl_SetRate(control, TRUE, 2) == MF_E_THINNING_UNSUPPORTED);
	CHECK(IMFRateControl_SetRate(control, FALSE, 2) == S_OK && hears('2') && IMFRateControl_GetRate(control, NULL, &rate) == S_OK && rate == 2);
	CHECK(IMFPresentationClock_GetTime(clock, &time) == S_OK);
	Sleep(50);
	CHECK(IMFPresentationClock_GetTime(clock, &later) == S_OK && later - time >= SECOND * 2 / 25);
	IMFRateControl_Release(control);
	CHECK(IMFPresentationClock_Stop(clock) == S_OK && hears('x') && IMFPresentationClock_Stop(clock) == MF_E_CLOCK_STATE_ALREADY_SET);
	CHECK(IMFPresentationClock_GetTime(clock, &time) == S_OK && !time);
	CHECK(IMFPresentationClock_RemoveClockStateSink(clock, &sink) == S_OK && count == 5);
}
