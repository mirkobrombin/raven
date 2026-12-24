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
