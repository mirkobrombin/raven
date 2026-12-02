/* SPDX-License-Identifier: MIT
 *
 * The engine's stream: float frames of the mastering voice's channels and rate, in a ring of ten quanta of which the thread keeps
 * LEAD_QUANTA mixed ahead of what the device has played. It wakes each period of the stream, one quantum, and runs a processing pass for
 * each quantum it hands on; a stopped engine hands on silence, as its voices wait.
 */
#include "xaudio2_private.h"

#define RING_QUANTA 10u
#define LEAD_QUANTA 3u

static void stream_fill(engine *owner)
{
	RavenAudioShared *shared = owner->shared;
	const voice *master = owner->mastering;
	const UINT32 quantum = master->input_frames, channels = master->channels, ring_frames = shared->buffer_frames;
	float *ring = (float *)((BYTE *)shared + RAVEN_AUDIO_DATA_OFFSET);
	const UINT64 heard = owner->running ? load64(&shared->read_frames) : 0;
	UINT64 target = heard + LEAD_QUANTA * quantum;
	if (target > load64(&shared->read_frames) + ring_frames)
		target = load64(&shared->read_frames) + ring_frames;
	while (owner->mixed + quantum <= target) {
		if (owner->started)
			mix_pass(owner, owner->pass);
		else
			memset(owner->pass, 0, quantum * channels * sizeof(float));
		for (UINT32 index = 0; index < quantum; ++index) {
			const UINT32 slot = (UINT32)((owner->mixed + index) % ring_frames);
			memcpy(ring + (SIZE_T)slot * channels, owner->pass + (SIZE_T)index * channels, channels * sizeof(float));
		}
		owner->mixed += quantum;
	}
	store64(&shared->write_frames, owner->mixed);
	if (!owner->running)
		owner->running = RavenAudioStart(owner->stream);
}

static DWORD WINAPI stream_main(void *context)
{
	engine *owner = context;
	const HANDLE waits[] = {owner->quit_event, owner->period_event};
	for (;;) {
		/* The period event drives the stream, and the timeout covers a period the sound server skips. */
		if (WaitForMultipleObjects(2, waits, FALSE, 20) == WAIT_OBJECT_0)
			return 0;
		EnterCriticalSection(&owner->lock);
		stream_fill(owner);
		LeaveCriticalSection(&owner->lock);
	}
}

HRESULT stream_open(engine *owner)
{
	const voice *master = owner->mastering;
	const WAVEFORMATEX format = {WAVE_FORMAT_IEEE_FLOAT, (WORD)master->channels, master->rate, master->rate * master->channels * 4,
		(WORD)(master->channels * 4), 32, 0};
	owner->pass = HeapAlloc(GetProcessHeap(), 0, master->input_frames * master->channels * sizeof(float));
	owner->period_event = CreateEventW(NULL, FALSE, FALSE, NULL);
	owner->quit_event = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (owner->pass && owner->period_event && owner->quit_event)
		owner->stream = RavenAudioOpen(&format, 0, RING_QUANTA * master->input_frames, master->input_frames, owner->period_event,
			&owner->shared);
	if (owner->stream) {
		owner->mixed = 0;
		stream_fill(owner);
		owner->thread = CreateThread(NULL, 0, stream_main, owner, 0, NULL);
	}
	if (!owner->thread) {
		stream_close(owner);
		return XAUDIO2_E_DEVICE_INVALIDATED;
	}
	return S_OK;
}

void stream_close(engine *owner)
{
	if (owner->thread) {
		SetEvent(owner->quit_event);
		WaitForSingleObject(owner->thread, INFINITE);
		CloseHandle(owner->thread);
		owner->thread = NULL;
	}
	if (owner->stream) {
		RavenAudioClose(owner->stream);
		owner->stream = NULL;
		owner->shared = NULL;
	}
	owner->running = FALSE;
	if (owner->period_event)
		CloseHandle(owner->period_event);
	if (owner->quit_event)
		CloseHandle(owner->quit_event);
	owner->period_event = owner->quit_event = NULL;
	HeapFree(GetProcessHeap(), 0, owner->pass);
	owner->pass = NULL;
}
