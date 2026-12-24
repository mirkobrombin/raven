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
