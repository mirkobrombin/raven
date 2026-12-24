/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: the clock, the buffers of messages and the port that plays them, and the IDirectMusic object that makes them. */
#include "music.h"

/* ---- the clock ---- */

static HRESULT WINAPI clock_query(IReferenceClock *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IReferenceClock) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

/* There is one clock, which is never gone. */
static ULONG WINAPI clock_reference(IReferenceClock *self)
{
	(void)self;
	return 2;
}

static ULONG WINAPI clock_release(IReferenceClock *self)
{
	(void)self;
	return 1;
}

REFERENCE_TIME clock_now(void)
{
	LARGE_INTEGER count, rate;
	QueryPerformanceCounter(&count);
	QueryPerformanceFrequency(&rate);
	return count.QuadPart / rate.QuadPart * SECOND + count.QuadPart % rate.QuadPart * SECOND / rate.QuadPart;
}

static HRESULT WINAPI clock_time(IReferenceClock *self, REFERENCE_TIME *out)
{
	(void)self;
	return out ? (*out = clock_now(), S_OK) : E_POINTER;
}

typedef struct {
	REFERENCE_TIME due, period;
	HANDLE event;
	BOOL semaphore;
	volatile LONG over;
	LONG references;
} advice;

static void drop_advice(advice *self)
{
	if (!InterlockedDecrement(&self->references))
		LocalFree(self);
}

static DWORD WINAPI advise_main(void *parameter)
{
	advice *const self = parameter;
	while (!self->over) {
		const REFERENCE_TIME left = self->due - clock_now();
		if (left > 0) {
			Sleep((DWORD)min(left / 10000 + 1, 50LL));
			continue;
		}
		if (self->semaphore)
			ReleaseSemaphore(self->event, 1, NULL);
		else
			SetEvent(self->event);
		if (!self->period)
			break;
		self->due += self->period;
	}
	drop_advice(self);
	return 0;
}

static HRESULT advise(REFERENCE_TIME due, REFERENCE_TIME period, HANDLE event, BOOL semaphore, DWORD_PTR *cookie)
{
	advice *const made = LocalAlloc(LPTR, sizeof *made);
	HANDLE thread;
	if (!made)
		return E_OUTOFMEMORY;
	made->due = due;
	made->period = period;
	made->event = event;
	made->semaphore = semaphore;
	made->references = 2;
	if (!(thread = CreateThread(NULL, 0, advise_main, made, 0, NULL))) {
		LocalFree(made);
		return E_OUTOFMEMORY;
	}
	CloseHandle(thread);
	*cookie = (DWORD_PTR)made;
	return S_OK;
}

static HRESULT WINAPI clock_once(IReferenceClock *self, REFERENCE_TIME base, REFERENCE_TIME after, HEVENT event, DWORD_PTR *cookie)
{
	(void)self;
	return cookie ? advise(base + after, 0, (HANDLE)event, FALSE, cookie) : E_POINTER;
}

static HRESULT WINAPI clock_again(IReferenceClock *self, REFERENCE_TIME start, REFERENCE_TIME period, HSEMAPHORE semaphore, DWORD_PTR *cookie)
{
	(void)self;
	return !cookie ? E_POINTER : period <= 0 ? E_INVALIDARG : advise(start, period, (HANDLE)semaphore, TRUE, cookie);
}

static HRESULT WINAPI clock_stop(IReferenceClock *self, DWORD_PTR cookie)
{
	(void)self;
	if (!cookie)
		return S_FALSE;
	((advice *)cookie)->over = TRUE;
	drop_advice((advice *)cookie);
	return S_OK;
}

static IReferenceClockVtbl clock_table = {clock_query, clock_reference, clock_release, clock_time, clock_once, clock_again, clock_stop};
static IReferenceClock clock = {&clock_table};

IReferenceClock *the_clock(void) { return &clock; }

/* ---- IDirectMusicBuffer ---- */

/* An event in a buffer: its bytes follow, up to a multiple of eight. */
typedef struct {
	DWORD size, group;
	REFERENCE_TIME after;
	DWORD structured, unused;
} packed_event;

typedef struct {
	thing thing;
	DWORD room, used, at;
	REFERENCE_TIME start;
	GUID format;
	BYTE data[];
} buffer;

static buffer *of_buffer(IDirectMusicBuffer *self) { return (buffer *)self; }
static DWORD step_of(DWORD size) { return sizeof(packed_event) + ((size + 7) & ~7u); }

static HRESULT WINAPI buffer_flush(IDirectMusicBuffer *self)
{
	of_buffer(self)->used = of_buffer(self)->at = 0;
	of_buffer(self)->start = 0;
	return S_OK;
}

static HRESULT WINAPI buffer_total(IDirectMusicBuffer *self, REFERENCE_TIME *out)
{
	const buffer *const mine = of_buffer(self);
	DWORD at = 0;
	if (!out)
		return E_POINTER;
	*out = 0;
	while (at < mine->used) {
		const packed_event *const one = (const packed_event *)(mine->data + at);
		*out = max(*out, one->after);
		at += step_of(one->size);
	}
	return S_OK;
}

static HRESULT pack(buffer *mine, REFERENCE_TIME time, DWORD group, const BYTE *data, DWORD size, BOOL structured)
{
	packed_event *const made = (packed_event *)(mine->data + mine->used);
	if (!size)
		return E_INVALIDARG;
	if (size > mine->room || step_of(size) > mine->room - mine->used)
		return DMUS_E_BUFFER_FULL;
	if (!mine->used)
		mine->start = time;
	made->size = size;
	made->group = group;
	made->after = time - mine->start;
	made->structured = structured;
	memcpy(made + 1, data, size);
	mine->used += step_of(size);
	return S_OK;
}

static HRESULT WINAPI buffer_short(IDirectMusicBuffer *self, REFERENCE_TIME time, DWORD group, DWORD message)
{
	const BYTE status = (BYTE)message;
	if (status < 0x80)
		return DMUS_E_INVALID_EVENT;
	return pack(of_buffer(self), time, group, (const BYTE *)&message, status >= 0xc0 && status < 0xe0 ? 2 : status >= 0xf0 ? 1 : 3, TRUE);
}

static HRESULT WINAPI buffer_long(IDirectMusicBuffer *self, REFERENCE_TIME time, DWORD group, DWORD size, BYTE *data)
{
	return data ? pack(of_buffer(self), time, group, data, size, FALSE) : E_POINTER;
}

static HRESULT WINAPI buffer_rewind(IDirectMusicBuffer *self)
{
	of_buffer(self)->at = 0;
	return S_OK;
}

static HRESULT WINAPI buffer_next(IDirectMusicBuffer *self, REFERENCE_TIME *time, DWORD *group, DWORD *size, BYTE **data)
{
	buffer *const mine = of_buffer(self);
	packed_event *const one = (packed_event *)(mine->data + mine->at);
	if (mine->at >= mine->used)
		return S_FALSE;
	if (time)
		*time = mine->start + one->after;
	if (group)
		*group = one->group;
	if (size)
		*size = one->size;
	if (data)
		*data = (BYTE *)(one + 1);
	mine->at += step_of(one->size);
	return S_OK;
}

static HRESULT WINAPI buffer_raw(IDirectMusicBuffer *self, BYTE **out) { return out ? (*out = of_buffer(self)->data, S_OK) : E_POINTER; }
static HRESULT WINAPI buffer_start(IDirectMusicBuffer *self, REFERENCE_TIME *out) { return out ? (*out = of_buffer(self)->start, S_OK) : E_POINTER; }
static HRESULT WINAPI buffer_used(IDirectMusicBuffer *self, DWORD *out) { return out ? (*out = of_buffer(self)->used, S_OK) : E_POINTER; }
static HRESULT WINAPI buffer_room(IDirectMusicBuffer *self, DWORD *out) { return out ? (*out = of_buffer(self)->room, S_OK) : E_POINTER; }
static HRESULT WINAPI buffer_format(IDirectMusicBuffer *self, GUID *out) { return out ? (*out = of_buffer(self)->format, S_OK) : E_POINTER; }

static HRESULT WINAPI buffer_set_start(IDirectMusicBuffer *self, REFERENCE_TIME time)
{
	of_buffer(self)->start = time;
	return S_OK;
}

static HRESULT WINAPI buffer_set_used(IDirectMusicBuffer *self, DWORD size)
{
	if (size > of_buffer(self)->room)
		return DMUS_E_BUFFER_FULL;
	of_buffer(self)->used = size;
	return S_OK;
}

static IDirectMusicBufferVtbl buffer_table = {IDENTITY(IDirectMusicBuffer), buffer_flush, buffer_total, buffer_short, buffer_long, buffer_rewind,
	buffer_next, buffer_raw, buffer_start, buffer_used, buffer_room, buffer_format, buffer_set_start, buffer_set_used};

static const IID *const buffer_faces[] = {&IID_IDirectMusicBuffer, NULL};
static const kind buffer_kind = {.faces = buffer_faces};

/* ---- the port ---- */

enum { RATE = 44100, AHEAD = RATE / 12, ROOM = RATE / 2, MOST_GROUPS = 64 };

typedef struct {
	thing thing;
	engine *engine;
	IDirectSound *output;
	IDirectSoundBuffer *buffer;
	UINT channels;
	DMUS_PORTPARAMS params;
	DWORD priorities[MOST_GROUPS][16];
	BOOL active;
	HANDLE thread, quit;
	/* The frame of the ring that is written next, and when it is heard. */
	UINT place;
	REFERENCE_TIME heard;
} port;

static port *of_port(IDirectMusicPort *self) { return (port *)self; }

/* Keeps the ring filled a little ahead of the place where it is played. */
static void fill_port(port *self)
{
	const UINT frame = self->channels * 2;
	DWORD playing, writing, status = 0;
	UINT queued, wanted;
	REFERENCE_TIME now;
	void *parts[2];
	DWORD sizes[2];
	if (SUCCEEDED(IDirectSoundBuffer_GetStatus(self->buffer, &status)) && status & DSBSTATUS_BUFFERLOST)
		IDirectSoundBuffer_Restore(self->buffer);
	if (!(status & DSBSTATUS_PLAYING)) {
		IDirectSoundBuffer_Play(self->buffer, 0, 0, DSBPLAY_LOOPING);
		if (FAILED(IDirectSoundBuffer_GetCurrentPosition(self->buffer, NULL, &writing)))
			return;
		self->place = writing / frame;
		self->heard = 0;
	}
	if (FAILED(IDirectSoundBuffer_GetCurrentPosition(self->buffer, &playing, &writing)))
		return;
	now = clock_now();
	queued = (self->place + ROOM - playing / frame) % ROOM;
	/* After a long pause of this thread the ring ran dry: go on from where it is played now. */
	if (queued > ROOM / 2) {
		self->place = writing / frame;
		queued = (self->place + ROOM - playing / frame) % ROOM;
		self->heard = 0;
	}
	if (queued >= AHEAD)
		return;
	wanted = AHEAD - queued;
	/* The time runs on by what was played, and is set right when it is far from the clock. */
	now += (REFERENCE_TIME)queued * SECOND / RATE;
	if (self->heard < now - SECOND / 50 || self->heard > now + SECOND / 50)
		self->heard = now;
	if (FAILED(IDirectSoundBuffer_Lock(self->buffer, self->place * frame, wanted * frame, &parts[0], &sizes[0], &parts[1], &sizes[1], 0)))
		return;
	engine_render(self->engine, parts[0], sizes[0] / frame, self->channels, self->heard);
	if (parts[1])
		engine_render(self->engine, parts[1], sizes[1] / frame, self->channels, self->heard + (REFERENCE_TIME)(sizes[0] / frame) * SECOND / RATE);
	IDirectSoundBuffer_Unlock(self->buffer, parts[0], sizes[0], parts[1], sizes[1]);
	self->place = (self->place + wanted) % ROOM;
	self->heard += (REFERENCE_TIME)wanted * SECOND / RATE;
}

static DWORD WINAPI port_main(void *parameter)
{
	port *const self = parameter;
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
	do
		fill_port(self);
	while (WaitForSingleObject(self->quit, 10) == WAIT_TIMEOUT);
	return 0;
}

static void stop_port(port *self)
{
	if (!self->thread)
		return;
	SetEvent(self->quit);
	WaitForSingleObject(self->thread, INFINITE);
	CloseHandle(self->thread);
	self->thread = NULL;
	ResetEvent(self->quit);
	IDirectSoundBuffer_Stop(self->buffer);
}

static HRESULT start_port(port *self)
{
	if (self->thread)
		return S_OK;
	return (self->thread = CreateThread(NULL, 0, port_main, self, 0, NULL)) ? S_OK : E_OUTOFMEMORY;
}

static void destroy_port(thing *thing)
{
	port *const self = (port *)thing;
	stop_port(self);
	if (self->buffer)
		IDirectSoundBuffer_Release(self->buffer);
	if (self->output)
		IDirectSound_Release(self->output);
	if (self->quit)
		CloseHandle(self->quit);
	drop_engine(self->engine);
}

/* ---- IDirectMusicPort ---- */

static HRESULT WINAPI port_play(IDirectMusicPort *self, IDirectMusicBuffer *given)
{
	const buffer *const from = known(given, &buffer_kind);
	DWORD at = 0;
	if (!from)
		return given ? E_INVALIDARG : E_POINTER;
	while (at < from->used) {
		const packed_event *const one = (const packed_event *)(from->data + at);
		if (one->structured) {
			DWORD message = 0;
			memcpy(&message, one + 1, min(one->size, 4u));
			engine_message(of_port(self)->engine, from->start + one->after, one->group, message);
		} else {
			engine_exclusive(of_port(self)->engine, from->start + one->after, one->group, (const BYTE *)(one + 1), one->size);
		}
		at += step_of(one->size);
	}
	return S_OK;
}

static HRESULT WINAPI port_notify(IDirectMusicPort *self, HANDLE event)
{
	(void)self, (void)event;
	return DMUS_E_PORT_NOT_CAPTURE;
}

static HRESULT WINAPI port_read(IDirectMusicPort *self, IDirectMusicBuffer *into)
{
	(void)self, (void)into;
	return DMUS_E_PORT_NOT_CAPTURE;
}

/* What a program holds for an instrument that a port has. */
typedef struct {
	thing thing;
	DWORD patch;
	instrument *held;
	BOOL there;
} downloaded;

static IUnknownVtbl downloaded_table = {IDENTITY(IUnknown)};
static void destroy_downloaded(thing *self) { drop_instrument(((downloaded *)self)->held); }
static const IID *const downloaded_faces[] = {&IID_IDirectMusicDownloadedInstrument, NULL};
static const kind downloaded_kind = {.faces = downloaded_faces, .destroy = destroy_downloaded};

static HRESULT WINAPI port_download(IDirectMusicPort *self, IDirectMusicInstrument *given, IDirectMusicDownloadedInstrument **out, DMUS_NOTERANGE *ranges,
	DWORD count)
{
	instrument *const held = instrument_of(given);
	downloaded *made;
	(void)ranges, (void)count;
	if (!given || !out)
		return E_POINTER;
	*out = NULL;
	if (!held)
		return DMUS_E_BADINSTRUMENT;
	if (!(made = new_thing(sizeof *made, &downloaded_kind, &downloaded_table)))
		return E_OUTOFMEMORY;
	IDirectMusicInstrument_GetPatch(given, &made->patch);
	made->held = held;
	InterlockedIncrement(&held->references);
	if (!engine_download(of_port(self)->engine, held, made->patch)) {
		thing_release(&made->thing);
		return E_OUTOFMEMORY;
	}
	made->there = TRUE;
	*out = (IDirectMusicDownloadedInstrument *)made;
	return S_OK;
}

static HRESULT WINAPI port_unload(IDirectMusicPort *self, IDirectMusicDownloadedInstrument *given)
{
	downloaded *const mine = known(given, &downloaded_kind);
	if (!mine)
		return given ? E_INVALIDARG : E_POINTER;
	if (!mine->there)
		return DMUS_E_NOT_DOWNLOADED_TO_PORT;
	engine_unload(of_port(self)->engine, mine->patch, mine->held);
	mine->there = FALSE;
	return S_OK;
}

static HRESULT WINAPI port_clock(IDirectMusicPort *self, IReferenceClock **out)
{
	(void)self;
	return out ? (*out = the_clock(), S_OK) : E_POINTER;
}

static HRESULT WINAPI port_stats(IDirectMusicPort *self, DMUS_SYNTHSTATS *out)
{
	if (!out)
		return E_POINTER;
	if (out->dwSize < sizeof *out)
		return E_INVALIDARG;
	out->dwValidStats = DMUS_SYNTHSTATS_VOICES;
	out->dwVoices = engine_voices(of_port(self)->engine);
	return S_OK;
}

static HRESULT WINAPI port_compact(IDirectMusicPort *self)
{
	(void)self;
	return S_OK;
}

static void describe_synth(DMUS_PORTCAPS *out)
{
	const DWORD size = out->dwSize;
	memset(out, 0, sizeof *out);
	out->dwSize = size;
	out->dwFlags = DMUS_PC_DLS | DMUS_PC_DLS2 | DMUS_PC_SOFTWARESYNTH | DMUS_PC_DIRECTSOUND | DMUS_PC_SHAREABLE | DMUS_PC_AUDIOPATH | DMUS_PC_WAVE;
	out->guidPort = CLSID_DirectMusicSynth;
	out->dwClass = DMUS_PC_OUTPUTCLASS;
	out->dwType = DMUS_PORT_USER_MODE_SYNTH;
	out->dwMemorySize = DMUS_PC_SYSTEMMEMORY;
	out->dwMaxChannelGroups = MOST_GROUPS;
	out->dwMaxVoices = 1000;
	out->dwMaxAudioChannels = 2;
	out->dwEffectFlags = DMUS_EFFECT_REVERB;
	lstrcpyW(out->wszDescription, L"Microsoft Synthesizer");
}

static HRESULT WINAPI port_caps(IDirectMusicPort *self, DMUS_PORTCAPS *out)
{
	(void)self;
	if (!out)
		return E_POINTER;
	if (out->dwSize < sizeof *out)
		return E_INVALIDARG;
	describe_synth(out);
	return S_OK;
}

static HRESULT WINAPI port_device(IDirectMusicPort *self, DWORD code, void *in, DWORD in_size, void *out, DWORD out_size, DWORD *done, OVERLAPPED *later)
{
	(void)self, (void)code, (void)in, (void)in_size, (void)out, (void)out_size, (void)done, (void)later;
	return E_NOTIMPL;
}

static HRESULT WINAPI port_set_groups(IDirectMusicPort *self, DWORD count)
{
	if (!count || count > MOST_GROUPS)
		return E_INVALIDARG;
	of_port(self)->params.dwChannelGroups = count;
	return S_OK;
}

static HRESULT WINAPI port_groups(IDirectMusicPort *self, DWORD *out) { return out ? (*out = of_port(self)->params.dwChannelGroups, S_OK) : E_POINTER; }

static HRESULT WINAPI port_activate(IDirectMusicPort *self, BOOL active)
{
	port *const mine = of_port(self);
	if (!!active == mine->active)
		return S_FALSE;
	mine->active = !!active;
	if (active)
		return start_port(mine);
	stop_port(mine);
	return S_OK;
}

static HRESULT WINAPI port_set_priority(IDirectMusicPort *self, DWORD group, DWORD channel, DWORD priority)
{
	if (!group || group > MOST_GROUPS || channel > 15)
		return E_INVALIDARG;
	of_port(self)->priorities[group - 1][channel] = priority;
	return S_OK;
}

static HRESULT WINAPI port_priority(IDirectMusicPort *self, DWORD group, DWORD channel, DWORD *out)
{
	if (!out)
		return E_POINTER;
	if (!group || group > MOST_GROUPS || channel > 15)
		return E_INVALIDARG;
	*out = of_port(self)->priorities[group - 1][channel];
	return S_OK;
}

/* The program's own buffer takes the place of the port's; it has to have a format that the port can fill. */
static HRESULT WINAPI port_set_output(IDirectMusicPort *self, IDirectSound *output, IDirectSoundBuffer *into)
{
	(void)output, (void)into;
	return of_port(self)->active ? DMUS_E_ALREADY_ACTIVATED : S_OK;
}

static HRESULT WINAPI port_format(IDirectMusicPort *self, WAVEFORMATEX *out, DWORD *size, DWORD *buffer)
{
	const port *const mine = of_port(self);
	const WAVEFORMATEX format = {WAVE_FORMAT_PCM, (WORD)mine->channels, RATE, RATE * mine->channels * 2, (WORD)(mine->channels * 2), 16, 0};
	if (!size)
		return E_POINTER;
	if (out)
		memcpy(out, &format, min(*size, (DWORD)sizeof format));
	*size = sizeof format;
	if (buffer)
		*buffer = ROOM * mine->channels * 2;
	return S_OK;
}

static IDirectMusicPortVtbl port_table = {IDENTITY(IDirectMusicPort), port_play, port_notify, port_read, port_download, port_unload, port_clock, port_stats,
	port_compact, port_caps, port_device, port_set_groups, port_groups, port_activate, port_set_priority, port_priority, port_set_output, port_format};

static const IID *const port_faces[] = {&IID_IDirectMusicPort, NULL};
static const kind port_kind = {.faces = port_faces, .destroy = destroy_port};

engine *engine_of(IDirectMusicPort *face)
{
	port *const mine = known(face, &port_kind);
	return mine ? mine->engine : NULL;
}

IDirectSoundBuffer *buffer_of(IDirectMusicPort *face)
{
	port *const mine = known(face, &port_kind);
	return mine ? mine->buffer : NULL;
}

HRESULT open_output(IDirectSound *given, HWND window, IDirectSound **out)
{
	HRESULT status;
	if ((*out = given)) {
		IDirectSound_AddRef(given);
		return S_OK;
	}
	if (SUCCEEDED(status = DirectSoundCreate8(NULL, (IDirectSound8 **)out, NULL)))
		IDirectSound_SetCooperativeLevel(*out, window ? window : GetDesktopWindow(), DSSCL_PRIORITY);
	return status;
}

HRESULT new_port(IDirectSound *output, const DMUS_PORTPARAMS *params, BOOL three, IDirectMusicPort **out)
{
	port *const made = new_thing(sizeof *made, &port_kind, &port_table);
	WAVEFORMATEX format = {.wFormatTag = WAVE_FORMAT_PCM, .nChannels = 2, .nSamplesPerSec = RATE, .wBitsPerSample = 16};
	DSBUFFERDESC wanted = {.dwSize = sizeof wanted, .dwFlags = DSBCAPS_GETCURRENTPOSITION2 | DSBCAPS_GLOBALFOCUS | DSBCAPS_CTRLVOLUME | DSBCAPS_CTRLFREQUENCY,
		.lpwfxFormat = &format};
	HRESULT status;
	*out = NULL;
	if (!made)
		return E_OUTOFMEMORY;
	made->params = *params;
	made->params.dwSampleRate = RATE;
	/* A sound with a place in the room is mono. */
	made->channels = format.nChannels = three || (params->dwValidParams & DMUS_PORTPARAMS_AUDIOCHANNELS && params->dwAudioChannels == 1) ? 1 : 2;
	wanted.dwFlags |= three ? DSBCAPS_CTRL3D : DSBCAPS_CTRLPAN;
	format.nBlockAlign = format.nChannels * 2;
	format.nAvgBytesPerSec = RATE * format.nBlockAlign;
	wanted.dwBufferBytes = ROOM * format.nBlockAlign;
	made->output = output;
	IDirectSound_AddRef(output);
	if (!(made->engine = new_engine(RATE)) || !(made->quit = CreateEventW(NULL, FALSE, FALSE, NULL)))
		status = E_OUTOFMEMORY;
	else
		status = IDirectSound_CreateSoundBuffer(output, &wanted, &made->buffer, NULL);
	if (FAILED(status)) {
		thing_release(&made->thing);
		return status;
	}
	*out = (IDirectMusicPort *)made;
	return S_OK;
}

/* ---- IDirectMusic ---- */

typedef struct {
	thing thing;
	IDirectSound *output;
	HWND window;
} music;

static const GUID system_clock = {0x58d58419, 0x71b4, 0x11d1, {0xa7, 0x4c, 0x00, 0x00, 0xf8, 0x75, 0xac, 0x12}};

static HRESULT WINAPI music_enumerate(IDirectMusic8 *self, DWORD index, DMUS_PORTCAPS *out)
{
	(void)self;
	if (!out)
		return E_POINTER;
	if (out->dwSize < sizeof *out)
		return E_INVALIDARG;
	if (index)
		return S_FALSE;
	describe_synth(out);
	return S_OK;
}

static HRESULT WINAPI music_buffer(IDirectMusic8 *self, DMUS_BUFFERDESC *wanted, IDirectMusicBuffer **out, IUnknown *outer)
{
	static const GUID midi = {0x1d262760, 0xe957, 0x11cf, {0xa5, 0xd6, 0x28, 0xdb, 0x04, 0xc1, 0x00, 0x00}};
	const GUID none = {0};
	buffer *made;
	(void)self;
	if (!wanted || !out)
		return E_POINTER;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	if (wanted->dwSize < sizeof *wanted || wanted->cbBuffer > 0x7fffff00)
		return E_INVALIDARG;
	if (!(made = new_thing(sizeof *made + ((wanted->cbBuffer + 7) & ~7u), &buffer_kind, &buffer_table)))
		return E_OUTOFMEMORY;
	made->room = (wanted->cbBuffer + 7) & ~7u;
	made->format = same(&wanted->guidBufferFormat, &none) ? midi : wanted->guidBufferFormat;
	*out = (IDirectMusicBuffer *)made;
	return S_OK;
}

static HRESULT WINAPI music_port(IDirectMusic8 *self, REFCLSID identity, DMUS_PORTPARAMS *params, IDirectMusicPort **out, IUnknown *outer)
{
	music *const mine = (music *)self;
	const GUID none = {0};
	DMUS_PORTPARAMS used = {.dwSize = sizeof used};
	const DWORD known_params = DMUS_PORTPARAMS_VOICES | DMUS_PORTPARAMS_CHANNELGROUPS | DMUS_PORTPARAMS_AUDIOCHANNELS | DMUS_PORTPARAMS_SAMPLERATE |
		DMUS_PORTPARAMS_EFFECTS | DMUS_PORTPARAMS_SHARE | DMUS_PORTPARAMS_FEATURES;
	HRESULT status;
	if (!identity || !params || !out)
		return E_POINTER;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	if (!same(identity, &CLSID_DirectMusicSynth) && !same(identity, &GUID_Synth_Default) && !same(identity, &none))
		return REGDB_E_CLASSNOTREG;
	/* Programs made for DirectX 7 have a shorter structure. */
	if (params->dwSize < sizeof(DMUS_PORTPARAMS7))
		return E_INVALIDARG;
	memcpy(&used, params, min(params->dwSize, (DWORD)sizeof used));
	if (!(used.dwValidParams & DMUS_PORTPARAMS_VOICES) || !used.dwVoices)
		used.dwVoices = 32;
	if (!(used.dwValidParams & DMUS_PORTPARAMS_CHANNELGROUPS) || !used.dwChannelGroups)
		used.dwChannelGroups = 1;
	used.dwChannelGroups = min(used.dwChannelGroups, (DWORD)MOST_GROUPS);
	if (!(used.dwValidParams & DMUS_PORTPARAMS_AUDIOCHANNELS) || !used.dwAudioChannels)
		used.dwAudioChannels = 2;
	used.dwSize = sizeof used;
	used.dwValidParams &= known_params;
	if (!mine->output && FAILED(status = open_output(NULL, mine->window, &mine->output)))
		return status;
	if (FAILED(status = new_port(mine->output, &used, FALSE, out)))
		return status;
	used.dwSampleRate = RATE;
	used.dwValidParams = params->dwValidParams & known_params;
	memcpy(&params->dwValidParams, &used.dwValidParams, min(params->dwSize, (DWORD)sizeof used) - sizeof used.dwSize);
	return S_OK;
}

static HRESULT WINAPI music_clocks(IDirectMusic8 *self, DWORD index, DMUS_CLOCKINFO *out)
{
	(void)self;
	if (!out)
		return E_POINTER;
	if (index)
		return S_FALSE;
	out->ctType = DMUS_CLOCK_SYSTEM;
	out->guidClock = system_clock;
	lstrcpyW(out->wszDescription, L"System Clock");
	if (out->dwSize >= sizeof *out)
		out->dwFlags = 0;
	return S_OK;
}

static HRESULT WINAPI music_clock(IDirectMusic8 *self, GUID *identity, IReferenceClock **out)
{
	(void)self;
	if (identity)
		*identity = system_clock;
	if (out)
		*out = the_clock();
	return S_OK;
}

static HRESULT WINAPI music_set_clock(IDirectMusic8 *self, REFGUID identity)
{
	(void)self;
	return !identity ? E_POINTER : same(identity, &system_clock) ? S_OK : E_INVALIDARG;
}

static HRESULT WINAPI music_activate(IDirectMusic8 *self, BOOL active)
{
	(void)self, (void)active;
	return S_OK;
}

static HRESULT WINAPI music_default(IDirectMusic8 *self, GUID *out)
{
	(void)self;
	return out ? (*out = CLSID_DirectMusicSynth, S_OK) : E_POINTER;
}

static HRESULT WINAPI music_output(IDirectMusic8 *self, IDirectSound *output, HWND window)
{
	music *const mine = (music *)self;
	if (output)
		IDirectSound_AddRef(output);
	if (mine->output)
		IDirectSound_Release(mine->output);
	mine->output = output;
	mine->window = window;
	return S_OK;
}

static HRESULT WINAPI music_other_clock(IDirectMusic8 *self, IReferenceClock *given)
{
	(void)self;
	return given ? S_OK : E_POINTER;
}

static IDirectMusic8Vtbl music_table = {IDENTITY(IDirectMusic8), music_enumerate, music_buffer, music_port, music_clocks, music_clock, music_set_clock,
	music_activate, music_default, music_output, music_other_clock};

static void destroy_music(thing *self)
{
	if (((music *)self)->output)
		IDirectSound_Release(((music *)self)->output);
}

static const IID *const music_faces[] = {&IID_IDirectMusic, &IID_IDirectMusic2, &IID_IDirectMusic8, NULL};
static const kind music_kind = {.faces = music_faces, .destroy = destroy_music};

IDirectSound *output_of(IDirectMusic *face)
{
	music *const mine = known(face, &music_kind);
	return mine ? mine->output : NULL;
}

HRESULT new_music(REFIID iid, void **out) { return hand_out(new_thing(sizeof(music), &music_kind, &music_table), iid, out); }
