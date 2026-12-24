/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the filter that plays sound. A sample waits until the endpoint has room for it, so the endpoint sets the pace of
 * everything above, and the filter's clock shows the time of what is heard. */
#include "quartz.h"
#include <audioclient.h>
#include <mmdeviceapi.h>

/* What the endpoint holds, in 100 ns, and the least volume, in hundredths of a decibel. */
enum { HELD = 2000000, SILENT = -10000 };

typedef struct {
	filter filter;
	IReferenceClock time;
	IBasicAudio audio;
	IAMFilterMiscFlags flags;
	IUnknown *seeking;
	alarms alarms;
	/* Taken for the endpoint, never while waiting for it. */
	CRITICAL_SECTION lock;
	IAudioClient *client;
	IAudioRenderClient *render;
	IAudioClock *position;
	WAVEFORMATEX *format;
	UINT32 room;
	/* room_made: the endpoint has room, or the state is another one. ready: a first sample is there, or none will come. */
	HANDLE room_made, ready, watch, leave;
	/* The frames handed to the endpoint since the last reset. */
	UINT64 written;
	BOOL playing, complete, told;
	LONG volume, balance;
	/* What the clock of the system lacks to show the time of the sound. */
	CRITICAL_SECTION clock_lock;
	REFERENCE_TIME offset, last;
} sounder;

/* ---- the endpoint ---- */

static UINT64 heard(sounder *self)
{
	UINT64 at = 0, frequency = 0;
	if (!self->position || FAILED(IAudioClock_GetPosition(self->position, &at, NULL)) || FAILED(IAudioClock_GetFrequency(self->position, &frequency)) ||
		!frequency)
		return 0;
	return frequency == self->format->nSamplesPerSec ? at : at / frequency * self->format->nSamplesPerSec + at % frequency * self->format->nSamplesPerSec / frequency;
}

static REFERENCE_TIME time_of(const sounder *self, UINT64 frames) { return (REFERENCE_TIME)(frames * 10000000 / self->format->nSamplesPerSec); }

/* 10^(-hundredths / 2000), without a mathematics library. */
static float loudness(LONG hundredths)
{
	double factor = 0.99884937198, result = 1;
	LONG left;
	if (hundredths <= SILENT)
		return 0;
	for (left = -hundredths; left > 0; left >>= 1, factor *= factor)
		if (left & 1)
			result *= factor;
	return (float)result;
}

static void set_levels(sounder *self)
{
	IAudioStreamVolume *levels;
	UINT32 channel;
	if (!self->client || FAILED(IAudioClient_GetService(self->client, &IID_IAudioStreamVolume, (void **)&levels)))
		return;
	for (channel = 0; channel < self->format->nChannels; ++channel) {
		const LONG side = channel == 0 && self->balance > 0 ? -self->balance : channel == 1 && self->balance < 0 ? self->balance : 0;
		IAudioStreamVolume_SetChannelVolume(levels, channel, loudness(self->volume) * loudness(self->format->nChannels == 2 ? side : 0));
	}
	IAudioStreamVolume_Release(levels);
}

static void close_endpoint(sounder *self)
{
	if (self->client)
		IAudioClient_Stop(self->client);
	if (self->position)
		IAudioClock_Release(self->position);
	if (self->render)
		IAudioRenderClient_Release(self->render);
	if (self->client)
		IAudioClient_Release(self->client);
	CoTaskMemFree(self->format);
	self->position = NULL;
	self->render = NULL;
	self->client = NULL;
	self->format = NULL;
}

/* The format as the endpoint takes it: one of more than two channels says which they are. */
static WAVEFORMATEX *endpoint_format(const AM_MEDIA_TYPE *type)
{
	const WAVEFORMATEX *const given = (const WAVEFORMATEX *)type->pbFormat;
	WAVEFORMATEXTENSIBLE *const made = CoTaskMemAlloc(sizeof *made + type->cbFormat);
	if (!made)
		return NULL;
	memset(made, 0, sizeof *made);
	memcpy(made, given, type->cbFormat);
	if (type->cbFormat < sizeof *given)
		made->Format.cbSize = 0;
	if (given->nChannels > 2 && given->wFormatTag != WAVE_FORMAT_EXTENSIBLE) {
		made->Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
		made->Format.cbSize = sizeof *made - sizeof made->Format;
		made->Samples.wValidBitsPerSample = given->wBitsPerSample;
		made->dwChannelMask = given->nChannels == 6 ? 0x3f : given->nChannels == 8 ? 0x63f : (1u << given->nChannels) - 1;
		made->SubFormat = given->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ? MEDIASUBTYPE_IEEE_FLOAT : MEDIASUBTYPE_PCM;
	}
	return &made->Format;
}

static HRESULT open_endpoint(sounder *self, const AM_MEDIA_TYPE *type)
{
	IMMDeviceEnumerator *devices;
	IMMDevice *device = NULL;
	HRESULT status;
	if (!(self->format = endpoint_format(type)))
		return E_OUTOFMEMORY;
	if (FAILED(status = CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_INPROC_SERVER, &IID_IMMDeviceEnumerator, (void **)&devices)))
		return status;
	status = IMMDeviceEnumerator_GetDefaultAudioEndpoint(devices, eRender, eMultimedia, &device);
	IMMDeviceEnumerator_Release(devices);
	if (FAILED(status))
		return VFW_E_NO_AUDIO_HARDWARE;
	status = IMMDevice_Activate(device, &IID_IAudioClient, CLSCTX_INPROC_SERVER, NULL, (void **)&self->client);
	IMMDevice_Release(device);
	/* The endpoint has a rate of its own; what it plays is converted to it. */
	if (SUCCEEDED(status) && SUCCEEDED(status = IAudioClient_Initialize(self->client, AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
		AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, HELD, 0, self->format, NULL)) &&
		SUCCEEDED(status = IAudioClient_SetEventHandle(self->client, self->room_made)) &&
		SUCCEEDED(status = IAudioClient_GetBufferSize(self->client, &self->room)) &&
		SUCCEEDED(status = IAudioClient_GetService(self->client, &IID_IAudioRenderClient, (void **)&self->render)) &&
		SUCCEEDED(status = IAudioClient_GetService(self->client, &IID_IAudioClock, (void **)&self->position)))
		set_levels(self);
	return status;
}

/* Empties the endpoint, whose position is then zero. */
static void rewind(sounder *self)
{
	EnterCriticalSection(&self->lock);
	if (self->client) {
		IAudioClient_Stop(self->client);
		IAudioClient_Reset(self->client);
	}
	self->written = 0;
	self->playing = self->complete = self->told = FALSE;
	LeaveCriticalSection(&self->lock);
}

/* ---- samples ---- */

/* Silence when there are no bytes. */
static HRESULT put(sounder *self, const BYTE *bytes, UINT32 frames)
{
	BYTE *to;
	HRESULT status = IAudioRenderClient_GetBuffer(self->render, frames, &to);
	if (FAILED(status))
		return status;
	if (bytes)
		memcpy(to, bytes, (SIZE_T)frames * self->format->nBlockAlign);
	self->written += frames;
	return IAudioRenderClient_ReleaseBuffer(self->render, frames, bytes ? 0 : AUDCLNT_BUFFERFLAGS_SILENT);
}

/* Writes as much of the sample as there is room for, with the silence before it when it belongs later. A part that is late is left out. */
static HRESULT put_some(sounder *self, const BYTE *bytes, UINT32 frames, UINT32 *used, const LONGLONG *place)
{
	const LONGLONG ignored = self->format->nSamplesPerSec / 50;
	UINT32 held;
	HRESULT status = S_OK;
	EnterCriticalSection(&self->lock);
	if (SUCCEEDED(status = IAudioClient_GetCurrentPadding(self->client, &held))) {
		const UINT32 room = self->room - held;
		const LONGLONG early = place ? *place + *used - (LONGLONG)self->written : 0;
		if (early > ignored)
			status = room ? put(self, NULL, (UINT32)min(early, room)) : S_OK;
		else if (early < -ignored)
			*used += (UINT32)min(-early, frames - *used);
		else if (room) {
			const UINT32 count = min(room, frames - *used);
			status = put(self, bytes + (SIZE_T)*used * self->format->nBlockAlign, count);
			*used += count;
		}
		if (SUCCEEDED(status) && room)
			SetEvent(self->ready);
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT sound_receive(pin *self, IMediaSample *sample)
{
	sounder *const mine = (sounder *)self->owner;
	REFERENCE_TIME start, stop;
	LONGLONG place = 0;
	UINT32 used = 0, frames;
	BOOL timed;
	BYTE *bytes;
	HRESULT status = IMediaSample_GetPointer(sample, &bytes);
	if (FAILED(status))
		return status;
	frames = IMediaSample_GetActualDataLength(sample) / mine->format->nBlockAlign;
	if ((timed = SUCCEEDED(IMediaSample_GetTime(sample, &start, &stop)))) {
		place = start * (LONGLONG)mine->format->nSamplesPerSec / 10000000;
		/* What belongs before the start is never heard. */
		if (place < 0)
			used = (UINT32)min(-place, frames);
	}
	while (used < frames) {
		const UINT32 before = used;
		const UINT64 written = mine->written;
		if (self->flushing)
			return S_FALSE;
		if (mine->filter.state == State_Stopped)
			return VFW_E_WRONG_STATE;
		if (FAILED(status = put_some(mine, bytes, frames, &used, timed ? &place : NULL))) {
			tell_graph(&mine->filter, EC_ERRORABORT, status, 0);
			return status;
		}
		if (used == before && mine->written == written)
			WaitForSingleObject(mine->room_made, 100);
	}
	return S_OK;
}

static HRESULT sound_ended(pin *self)
{
	sounder *const mine = (sounder *)self->owner;
	mine->complete = TRUE;
	SetEvent(mine->ready);
	return S_OK;
}

static HRESULT sound_run(filter *self, REFERENCE_TIME start);

static void sound_flush(pin *self, BOOL begins)
{
	sounder *const mine = (sounder *)self->owner;
	if (begins) {
		SetEvent(mine->room_made);
		ResetEvent(mine->ready);
	} else {
		rewind(mine);
		if (self->owner->state == State_Running)
			sound_run(self->owner, self->owner->started);
	}
}

/* Tells the graph once the last frame was heard. */
static DWORD WINAPI watch_end(void *argument)
{
	sounder *const self = argument;
	CoInitializeEx(NULL, COINIT_MULTITHREADED);
	while (WaitForSingleObject(self->leave, 20) == WAIT_TIMEOUT) {
		BOOL over;
		EnterCriticalSection(&self->lock);
		over = self->playing && self->complete && !self->told && heard(self) >= self->written;
		self->told |= over;
		LeaveCriticalSection(&self->lock);
		if (over)
			tell_graph(&self->filter, EC_COMPLETE, S_OK, (LONG_PTR)&self->filter.face);
	}
	CoUninitialize();
	return 0;
}

/* ---- the pin ---- */

static BOOL sound_accepts(pin *self, const AM_MEDIA_TYPE *type)
{
	const WAVEFORMATEX *const format = (const WAVEFORMATEX *)type->pbFormat;
	(void)self;
	if (!same(&type->majortype, &MEDIATYPE_Audio) || !same(&type->formattype, &FORMAT_WaveFormatEx) || type->cbFormat < sizeof(PCMWAVEFORMAT))
		return FALSE;
	return (format->wFormatTag == WAVE_FORMAT_PCM || format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT || format->wFormatTag == WAVE_FORMAT_EXTENSIBLE) &&
		format->nChannels && format->nBlockAlign && format->nSamplesPerSec;
}

static HRESULT sound_offer(pin *self, ULONG index, AM_MEDIA_TYPE *out)
{
	(void)self;
	if (index > 1)
		return VFW_S_NO_MORE_ITEMS;
	out->majortype = MEDIATYPE_Audio;
	out->subtype = index ? MEDIASUBTYPE_IEEE_FLOAT : MEDIASUBTYPE_PCM;
	return S_OK;
}

static HRESULT sound_joined(pin *self) { return open_endpoint((sounder *)self->owner, &self->type); }

static void sound_left(pin *self)
{
	sounder *const mine = (sounder *)self->owner;
	EnterCriticalSection(&mine->lock);
	close_endpoint(mine);
	LeaveCriticalSection(&mine->lock);
}

static const pin_class sound_pin = {.accepts = sound_accepts, .offer = sound_offer, .joined = sound_joined, .left = sound_left, .receive = sound_receive,
	.ended = sound_ended, .flush = sound_flush};

/* ---- running ---- */

static HRESULT sound_pause(filter *self)
{
	sounder *const mine = (sounder *)self;
	ResetEvent(mine->ready);
	ResetEvent(mine->leave);
	rewind(mine);
	self->pins[0]->ended = FALSE;
	if (!mine->client)
		SetEvent(mine->ready);
	else
		mine->watch = CreateThread(NULL, 0, watch_end, mine, 0, NULL);
	return S_OK;
}

static HRESULT sound_run(filter *self, REFERENCE_TIME start)
{
	sounder *const mine = (sounder *)self;
	HRESULT status = S_OK;
	(void)start;
	EnterCriticalSection(&mine->lock);
	if (mine->client && SUCCEEDED(status = IAudioClient_Start(mine->client)))
		mine->playing = TRUE;
	LeaveCriticalSection(&mine->lock);
	SetEvent(mine->room_made);
	return status;
}

static HRESULT sound_hold(filter *self)
{
	sounder *const mine = (sounder *)self;
	EnterCriticalSection(&mine->lock);
	if (mine->client)
		IAudioClient_Stop(mine->client);
	mine->playing = FALSE;
	LeaveCriticalSection(&mine->lock);
	return S_OK;
}
