/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: plays samples on an audio endpoint. Every frame written has its place on the time line, so where the endpoint is
 * tells the time: gaps between samples are filled with silence, and what is late is left out. */
#include "sound.h"

/* What the endpoint holds, in 100 ns. A change of volume is heard only after that. */
enum { HELD = 2000000 };
/* How many samples are asked for at once. */
enum { ASKED = 3 };

/* A sample that waits for its turn, or a marker. */
typedef struct item {
	struct item *next;
	IMFMediaBuffer *buffer;
	BYTE *bytes;
	UINT32 frames, used;
	LONGLONG time;
	BOOL timed;
	/* A marker is reported when everything written before it has been heard. */
	BOOL marker, ends;
	PROPVARIANT context;
	UINT64 place;
} item;

typedef struct {
	item *first, *last;
} queue;

struct sound {
	CRITICAL_SECTION lock;
	IMFMediaEventQueue *events;
	IMMDevice *device;
	GUID session;
	ISimpleAudioVolume *volume;
	IAudioClient *client;
	IAudioRenderClient *render;
	IAudioClock *position;
	IMFPresentationClock *clock;
	/* Set by the endpoint when it has room, and by whoever adds something. */
	HANDLE news, thread;
	UINT32 rate, block, room;
	queue waiting, written_markers;
	/* The frames in `waiting`, and those handed to the endpoint since the last start. */
	UINT64 queued, written;
	/* The time of the first frame since the last start. */
	LONGLONG anchor;
	MFCLOCK_STATE state;
	UINT32 asked;
	/* A start or stop makes a new turn. */
	UINT32 turn;
	/* complete: the last thing added ends the segment. ended: that end was written, and silence keeps the time going after it. */
	BOOL prerolling, complete, ended, starved, failed;
	volatile LONG leaving;
};

/* ---- the queue ---- */

static void append(queue *to, item *added)
{
	added->next = NULL;
	if (to->last)
		to->last->next = added;
	else
		to->first = added;
	to->last = added;
}

static item *take(queue *from)
{
	item *const taken = from->first;
	if (taken && !(from->first = taken->next))
		from->last = NULL;
	return taken;
}

static void free_item(item *old)
{
	if (old->buffer) {
		IMFMediaBuffer_Unlock(old->buffer);
		IMFMediaBuffer_Release(old->buffer);
	}
	PropVariantClear(&old->context);
	LocalFree(old);
}

static void say(sound *self, MediaEventType type, HRESULT status, const PROPVARIANT *value)
{
	IMFMediaEventQueue_QueueEventParamVar(self->events, type, &GUID_NULL, status, value);
}

static void report(sound *self, item *marker, HRESULT status)
{
	say(self, MEStreamSinkMarker, status, &marker->context);
	free_item(marker);
}

static void drop_waiting(sound *self)
{
	item *old;
	while ((old = take(&self->waiting)))
		if (old->marker)
			report(self, old, E_ABORT);
		else
			free_item(old);
	self->queued = 0;
	self->complete = FALSE;
}

static void report_written(sound *self)
{
	item *old;
	while ((old = take(&self->written_markers)))
		report(self, old, S_OK);
}

/* ---- playing ---- */

static LONGLONG frames_in(const sound *self, LONGLONG time) { return time * self->rate / 10000000; }
static LONGLONG time_of(const sound *self, UINT64 frames) { return (LONGLONG)(frames * 10000000 / self->rate); }

static UINT64 heard(sound *self)
{
	UINT64 bytes = 0, frequency = 0;
	if (!self->position || FAILED(IAudioClock_GetPosition(self->position, &bytes, NULL)) || FAILED(IAudioClock_GetFrequency(self->position, &frequency)) ||
		!frequency)
		return 0;
	return frequency == self->rate ? bytes : bytes / (frequency / self->rate);
}

/* Silence when there are no bytes. */
static BOOL put(sound *self, const BYTE *bytes, UINT32 frames)
{
	BYTE *room;
	if (FAILED(IAudioRenderClient_GetBuffer(self->render, frames, &room)))
		return FALSE;
	if (bytes)
		memcpy(room, bytes, (SIZE_T)frames * self->block);
	if (FAILED(IAudioRenderClient_ReleaseBuffer(self->render, frames, bytes ? 0 : AUDCLNT_BUFFERFLAGS_SILENT)))
		return FALSE;
	self->written += frames;
	return TRUE;
}

/* Writes a part of the first sample, or the silence before it, or passes over what is late. */
static BOOL put_sample(sound *self, item *sample, UINT32 *room)
{
	const LONGLONG early = sample->timed ? frames_in(self, sample->time - self->anchor) + sample->used - (LONGLONG)self->written : 0;
	const LONGLONG ignored = self->rate / 100;
	const UINT32 left = sample->frames - sample->used;
	UINT32 count;
	self->ended = FALSE;
	if (early > ignored) {
		count = early < *room ? (UINT32)early : *room;
		*room -= count;
		return put(self, NULL, count);
	}
	if (early < -ignored) {
		count = -early < left ? (UINT32)-early : left;
	} else {
		count = left < *room ? left : *room;
		if (count && !put(self, sample->bytes + (SIZE_T)sample->used * self->block, count))
			return FALSE;
		*room -= count;
	}
	sample->used += count;
	self->queued -= count;
	if (sample->used == sample->frames)
		free_item(take(&self->waiting));
	return TRUE;
}

static void fill(sound *self)
{
	UINT32 held, room;
	const HRESULT status = IAudioClient_GetCurrentPadding(self->client, &held);
	if (FAILED(status)) {
		if (!self->failed)
			say(self, MEError, status, NULL);
		self->failed = TRUE;
		return;
	}
	for (room = self->room - held; room;) {
		item *const next = self->waiting.first;
		if (!next) {
			if (self->ended)
				put(self, NULL, room);
			return;
		}
		if (next->marker) {
			next->place = self->written;
			self->ended |= next->ends;
			append(&self->written_markers, take(&self->waiting));
		} else if (!put_sample(self, next, &room))
			return;
	}
}

static void report_heard(sound *self)
{
	if (self->written_markers.first) {
		const UINT64 now = heard(self);
		while (self->written_markers.first && self->written_markers.first->place <= now)
			report(self, take(&self->written_markers), S_OK);
	}
}

/* Asks for samples until half a second waits, and tells when there is enough to start with. */
static void ask(sound *self)
{
	if (self->prerolling && (self->complete || self->queued >= self->rate / 5)) {
		self->prerolling = FALSE;
		say(self, MEStreamSinkPrerolled, S_OK, NULL);
	}
	if (!self->client || self->complete || (self->state != MFCLOCK_STATE_RUNNING && !self->prerolling))
		return;
	for (; self->asked < ASKED && self->queued < self->rate / 2; ++self->asked)
		say(self, MEStreamSinkRequestSample, S_OK, NULL);
}

/* After the endpoint ran dry, the next frame belongs where the clock is by then. Nothing changes when the clock shows the time of this
 * very sound. The clock is asked without the lock, because it asks for that time with its own lock held. */
static void catch_up(sound *self)
{
	IMFPresentationClock *clock = NULL;
	UINT32 turn;
	MFTIME now;
	EnterCriticalSection(&self->lock);
	turn = self->turn;
	if (self->state == MFCLOCK_STATE_RUNNING && self->starved && self->waiting.first) {
		self->starved = FALSE;
		if ((clock = self->clock))
			IMFPresentationClock_AddRef(clock);
	}
	LeaveCriticalSection(&self->lock);
	if (!clock)
		return;
	if (SUCCEEDED(IMFPresentationClock_GetTime(clock, &now))) {
		EnterCriticalSection(&self->lock);
		if (turn == self->turn && self->state == MFCLOCK_STATE_RUNNING) {
			const LONGLONG moved = now - self->anchor - time_of(self, self->written);
			if (moved > 100000)
				self->anchor += moved;
		}
		LeaveCriticalSection(&self->lock);
	}
	IMFPresentationClock_Release(clock);
}

static DWORD WINAPI play(void *argument)
{
	sound *const self = argument;
	const BOOL entered = SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED));
	while (!self->leaving) {
		catch_up(self);
		EnterCriticalSection(&self->lock);
		if (self->state == MFCLOCK_STATE_RUNNING) {
			if (!self->waiting.first && !self->ended && heard(self) >= self->written)
				self->starved = TRUE;
			else if (!self->starved || !self->waiting.first)
				fill(self);
			else
				SetEvent(self->news);
			report_heard(self);
		}
		ask(self);
		LeaveCriticalSection(&self->lock);
		WaitForSingleObject(self->news, INFINITE);
	}
	if (entered)
		CoUninitialize();
	return 0;
}

/* ---- what is played ---- */

static HRESULT add(sound *self, item *added)
{
	HRESULT status = S_OK;
	EnterCriticalSection(&self->lock);
	if (self->leaving)
		status = MF_E_STREAMSINK_REMOVED;
	else if (!self->client)
		status = MF_E_NOT_INITIALIZED;
	else {
		if (!added->marker) {
			added->frames /= self->block;
			self->queued += added->frames;
			if (self->asked)
				--self->asked;
		}
		self->complete = added->ends;
		append(&self->waiting, added);
		SetEvent(self->news);
	}
	LeaveCriticalSection(&self->lock);
	if (FAILED(status))
		free_item(added);
	return status;
}

HRESULT add_sound(sound *self, IMFSample *sample)
{
	item *added;
	DWORD length;
	HRESULT status;
	if (!sample)
		return E_POINTER;
	if (!(added = LocalAlloc(LPTR, sizeof *added)))
		return E_OUTOFMEMORY;
	added->timed = SUCCEEDED(IMFSample_GetSampleTime(sample, &added->time));
	if (SUCCEEDED(status = IMFSample_ConvertToContiguousBuffer(sample, &added->buffer)) &&
		FAILED(status = IMFMediaBuffer_Lock(added->buffer, &added->bytes, NULL, &length))) {
		IMFMediaBuffer_Release(added->buffer);
		added->buffer = NULL;
	}
	if (FAILED(status)) {
		free_item(added);
		return status;
	}
	added->frames = length;
	return add(self, added);
}

HRESULT mark_sound(sound *self, BOOL ends, const PROPVARIANT *context)
{
	item *const added = LocalAlloc(LPTR, sizeof *added);
	HRESULT status;
	if (!added)
		return E_OUTOFMEMORY;
	added->marker = TRUE;
	added->ends = ends;
	if (context && FAILED(status = PropVariantCopy(&added->context, context))) {
		free_item(added);
		return status;
	}
	return add(self, added);
}

HRESULT flush_sound(sound *self)
{
	EnterCriticalSection(&self->lock);
	drop_waiting(self);
	SetEvent(self->news);
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

HRESULT preroll_sound(sound *self)
{
	HRESULT status = S_OK;
	EnterCriticalSection(&self->lock);
	if (!self->client)
		status = MF_E_NOT_INITIALIZED;
	else {
		/* What was asked for before may never come. */
		self->prerolling = TRUE;
		self->asked = 0;
	}
	SetEvent(self->news);
	LeaveCriticalSection(&self->lock);
	return status;
}

/* ---- the clock ---- */

void set_sound_clock(sound *self, IMFPresentationClock *clock)
{
	IMFPresentationClock *old;
	EnterCriticalSection(&self->lock);
	old = self->clock;
	if ((self->clock = clock))
		IMFPresentationClock_AddRef(clock);
	LeaveCriticalSection(&self->lock);
	if (old)
		IMFPresentationClock_Release(old);
}

static HRESULT run(sound *self)
{
	const HRESULT status = IAudioClient_Start(self->client);
	if (SUCCEEDED(status))
		self->state = MFCLOCK_STATE_RUNNING;
	say(self, MEStreamSinkStarted, status, NULL);
	SetEvent(self->news);
	return status;
}

/* Empties the endpoint, whose position is then zero. */
static void rewind(sound *self)
{
	if (self->state == MFCLOCK_STATE_RUNNING)
		IAudioClient_Stop(self->client);
	IAudioClient_Reset(self->client);
	report_written(self);
	++self->turn;
	self->written = self->asked = 0;
	self->ended = self->starved = FALSE;
	self->state = MFCLOCK_STATE_STOPPED;
}

HRESULT start_sound(sound *self, LONGLONG offset)
{
	HRESULT status = S_OK;
	EnterCriticalSection(&self->lock);
	if (self->leaving)
		status = MF_E_SHUTDOWN;
	else if (!self->client)
		status = MF_E_NOT_INITIALIZED;
	else if (offset != PRESENTATION_CURRENT_POSITION || self->state == MFCLOCK_STATE_STOPPED) {
		rewind(self);
		/* A segment that has ended lies behind. */
		if (!self->waiting.first)
			self->complete = FALSE;
		self->anchor = offset == PRESENTATION_CURRENT_POSITION ? 0 : offset;
		fill(self);
		status = run(self);
	} else if (self->state == MFCLOCK_STATE_PAUSED)
		status = run(self);
	LeaveCriticalSection(&self->lock);
	return status;
}

HRESULT stop_sound(sound *self)
{
	EnterCriticalSection(&self->lock);
	if (self->client && self->state != MFCLOCK_STATE_STOPPED) {
		rewind(self);
		drop_waiting(self);
		self->anchor = 0;
		self->prerolling = FALSE;
		say(self, MEStreamSinkStopped, S_OK, NULL);
	}
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

HRESULT pause_sound(sound *self)
{
	HRESULT status = MF_E_INVALID_STATE_TRANSITION;
	EnterCriticalSection(&self->lock);
	if (self->state == MFCLOCK_STATE_RUNNING) {
		status = IAudioClient_Stop(self->client);
		self->state = MFCLOCK_STATE_PAUSED;
		say(self, MEStreamSinkPaused, S_OK, NULL);
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

HRESULT restart_sound(sound *self)
{
	HRESULT status = MF_E_INVALID_STATE_TRANSITION;
	EnterCriticalSection(&self->lock);
	if (self->state == MFCLOCK_STATE_PAUSED)
		status = run(self);
	LeaveCriticalSection(&self->lock);
	return status;
}

MFCLOCK_STATE sound_state(sound *self)
{
	MFCLOCK_STATE state;
	EnterCriticalSection(&self->lock);
	state = self->state;
	LeaveCriticalSection(&self->lock);
	return state;
}

LONGLONG sound_time(sound *self)
{
	LONGLONG time = 0;
	EnterCriticalSection(&self->lock);
	if (self->state != MFCLOCK_STATE_STOPPED)
		time = self->anchor + time_of(self, heard(self));
	LeaveCriticalSection(&self->lock);
	return time;
}

/* ---- the endpoint ---- */

HRESULT sound_type(sound *self, DWORD index, IMFMediaType **out)
{
	IAudioClient *client;
	WAVEFORMATEX *format, plain = {.wFormatTag = WAVE_FORMAT_PCM, .wBitsPerSample = 16};
	HRESULT status;
	if (index > 1)
		return MF_E_NO_MORE_TYPES;
	if (FAILED(status = IMMDevice_Activate(self->device, &IID_IAudioClient, CLSCTX_INPROC_SERVER, NULL, (void **)&client)))
		return status;
	if (SUCCEEDED(status = IAudioClient_GetMixFormat(client, &format))) {
		if (SUCCEEDED(status = MFCreateMediaType(out))) {
			plain.nChannels = format->nChannels;
			plain.nSamplesPerSec = format->nSamplesPerSec;
			plain.nBlockAlign = plain.nChannels * 2;
			plain.nAvgBytesPerSec = plain.nSamplesPerSec * plain.nBlockAlign;
			status = index ? MFInitMediaTypeFromWaveFormatEx(*out, &plain, sizeof plain) :
				MFInitMediaTypeFromWaveFormatEx(*out, format, sizeof *format + format->cbSize);
			if (FAILED(status)) {
				IMFMediaType_Release(*out);
				*out = NULL;
			}
		}
		CoTaskMemFree(format);
	}
	IAudioClient_Release(client);
	return status;
}

/* A client that has yet to be initialized with the format it is given back with. */
static HRESULT client_for(sound *self, IMFMediaType *type, IAudioClient **out, WAVEFORMATEX **format)
{
	WAVEFORMATEX *closest = NULL;
	GUID major;
	UINT32 size;
	HRESULT status;
	if (FAILED(IMFMediaType_GetMajorType(type, &major)) || !same(&major, &MFMediaType_Audio) ||
		FAILED(MFCreateWaveFormatExFromMFMediaType(type, format, &size, MFWaveFormatExConvertFlag_Normal)))
		return MF_E_INVALIDMEDIATYPE;
	if (SUCCEEDED(status = IMMDevice_Activate(self->device, &IID_IAudioClient, CLSCTX_INPROC_SERVER, NULL, (void **)out))) {
		if (IAudioClient_IsFormatSupported(*out, AUDCLNT_SHAREMODE_SHARED, *format, &closest) == S_OK)
			return S_OK;
		CoTaskMemFree(closest);
		IAudioClient_Release(*out);
		status = MF_E_INVALIDMEDIATYPE;
	}
	CoTaskMemFree(*format);
	return status;
}

HRESULT sound_plays(sound *self, IMFMediaType *type)
{
	IAudioClient *client;
	WAVEFORMATEX *format;
	const HRESULT status = client_for(self, type, &client, &format);
	if (SUCCEEDED(status)) {
		CoTaskMemFree(format);
		IAudioClient_Release(client);
	}
	return status;
}

static void drop_client(sound *self)
{
	if (self->position)
		IAudioClock_Release(self->position);
	if (self->render)
		IAudioRenderClient_Release(self->render);
	if (self->client)
		IAudioClient_Release(self->client);
	self->position = NULL;
	self->render = NULL;
	self->client = NULL;
}

static HRESULT set_client(sound *self, IAudioClient *client, const WAVEFORMATEX *format)
{
	HRESULT status = IAudioClient_Initialize(client, AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, HELD, 0, format, &self->session);
	if (FAILED(status))
		return status;
	drop_waiting(self);
	drop_client(self);
	self->client = client;
	IAudioClient_AddRef(client);
	self->rate = format->nSamplesPerSec;
	self->block = format->nBlockAlign;
	if (FAILED(status = IAudioClient_SetEventHandle(client, self->news)) || FAILED(status = IAudioClient_GetBufferSize(client, &self->room)) ||
		FAILED(status = IAudioClient_GetService(client, &IID_IAudioRenderClient, (void **)&self->render)) ||
		FAILED(status = IAudioClient_GetService(client, &IID_IAudioClock, (void **)&self->position)))
		drop_client(self);
	return status;
}

HRESULT set_sound_type(sound *self, IMFMediaType *type)
{
	IAudioClient *client;
	WAVEFORMATEX *format;
	HRESULT status = client_for(self, type, &client, &format);
	if (FAILED(status))
		return status;
	EnterCriticalSection(&self->lock);
	if (self->leaving)
		status = MF_E_STREAMSINK_REMOVED;
	else if (self->state != MFCLOCK_STATE_STOPPED)
		status = MF_E_INVALIDREQUEST;
	else
		status = set_client(self, client, format);
	LeaveCriticalSection(&self->lock);
	IAudioClient_Release(client);
	CoTaskMemFree(format);
	return status;
}

ISimpleAudioVolume *sound_volume(sound *self) { return self->volume; }

HRESULT sound_levels(sound *self, IAudioStreamVolume **out)
{
	HRESULT status = MF_E_NOT_INITIALIZED;
	EnterCriticalSection(&self->lock);
	if (self->client)
		status = IAudioClient_GetService(self->client, &IID_IAudioStreamVolume, (void **)out);
	LeaveCriticalSection(&self->lock);
	return status;
}

/* ---- opening ---- */

static HRESULT find_endpoint(IMFAttributes *wanted, IMMDevice **out)
{
	IMMDeviceEnumerator *devices;
	WCHAR *id = NULL;
	UINT32 length, role = eMultimedia;
	BOOL named, by_role;
	HRESULT status;
	named = wanted && SUCCEEDED(IMFAttributes_GetAllocatedString(wanted, &MF_AUDIO_RENDERER_ATTRIBUTE_ENDPOINT_ID, &id, &length));
	by_role = wanted && SUCCEEDED(IMFAttributes_GetUINT32(wanted, &MF_AUDIO_RENDERER_ATTRIBUTE_ENDPOINT_ROLE, &role));
	status = named && by_role ? E_INVALIDARG :
		CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_INPROC_SERVER, &IID_IMMDeviceEnumerator, (void **)&devices);
	if (SUCCEEDED(status)) {
		status = named ? IMMDeviceEnumerator_GetDevice(devices, id, out) : IMMDeviceEnumerator_GetDefaultAudioEndpoint(devices, eRender, role, out);
		if (FAILED(status))
			status = MF_E_NO_AUDIO_PLAYBACK_DEVICE;
		IMMDeviceEnumerator_Release(devices);
	}
	CoTaskMemFree(id);
	return status;
}

static HRESULT open_volume(sound *self)
{
	IAudioSessionManager *sessions;
	HRESULT status = IMMDevice_Activate(self->device, &IID_IAudioSessionManager, CLSCTX_INPROC_SERVER, NULL, (void **)&sessions);
	if (FAILED(status))
		return status;
	status = IAudioSessionManager_GetSimpleAudioVolume(sessions, &self->session, 0, &self->volume);
	IAudioSessionManager_Release(sessions);
	return status;
}

HRESULT open_sound(IMFAttributes *wanted, IMFMediaEventQueue *events, sound **out)
{
	sound *const self = LocalAlloc(LPTR, sizeof *self);
	HRESULT status;
	if (!self)
		return E_OUTOFMEMORY;
	InitializeCriticalSection(&self->lock);
	self->events = events;
	self->state = MFCLOCK_STATE_STOPPED;
	if (wanted)
		IMFAttributes_GetGUID(wanted, &MF_AUDIO_RENDERER_ATTRIBUTE_SESSION_ID, &self->session);
	if (SUCCEEDED(status = find_endpoint(wanted, &self->device)) && SUCCEEDED(status = open_volume(self)) &&
		(!(self->news = CreateEventW(NULL, FALSE, FALSE, NULL)) || !(self->thread = CreateThread(NULL, 0, play, self, 0, NULL))))
		status = HRESULT_FROM_WIN32(GetLastError());
	if (FAILED(status)) {
		free_sound(self);
		return status;
	}
	*out = self;
	return S_OK;
}

void end_sound(sound *self)
{
	HANDLE thread;
	EnterCriticalSection(&self->lock);
	InterlockedExchange(&self->leaving, 1);
	thread = self->thread;
	self->thread = NULL;
	LeaveCriticalSection(&self->lock);
	if (thread) {
		SetEvent(self->news);
		WaitForSingleObject(thread, INFINITE);
		CloseHandle(thread);
	}
	stop_sound(self);
	set_sound_clock(self, NULL);
}

void free_sound(sound *self)
{
	end_sound(self);
	drop_waiting(self);
	drop_client(self);
	if (self->volume)
		ISimpleAudioVolume_Release(self->volume);
	if (self->device)
		IMMDevice_Release(self->device);
	if (self->news)
		CloseHandle(self->news);
	DeleteCriticalSection(&self->lock);
	LocalFree(self);
}
