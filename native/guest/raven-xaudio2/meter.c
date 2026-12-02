/* SPDX-License-Identifier: MIT
 *
 * XAudio2's volume meter, CreateAudioVolumeMeter: it passes its frames on unchanged, in place, and keeps the peak and the RMS of each
 * channel over its last pass, which a program reads as its parameters into arrays of its own, one value a channel.
 */
#include "xaudio2_private.h"
#include <math.h>

/* XAUDIO2FX_VOLUMEMETER_LEVELS, packed as xaudio2fx.h packs it. */
#pragma pack(push, 1)
typedef struct levels {
	float *peaks, *rms;
	UINT32 channels;
} levels;
#pragma pack(pop)

/* {4fc3b166-972a-40cf-bc37-7db03db2fba3}, the class the volume meter registers. */
static const GUID clsid_volume_meter = {0x4fc3b166, 0x972a, 0x40cf, {0xbc, 0x37, 0x7d, 0xb0, 0x3d, 0xb2, 0xfb, 0xa3}};

static BOOL meter_formats(UINT32 in, UINT32 out, UINT32 rate) { return in == out && in <= XAUDIO2_MAX_AUDIO_CHANNELS; }

/* The state: each channel's peak, then its RMS. */
static HRESULT meter_lock(builtin *self)
{
	self->state = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, self->in_channels * 2 * sizeof(float));
	return self->state ? S_OK : E_OUTOFMEMORY;
}

static void meter_process(builtin *self, const float *in, float *out, UINT32 frames, BOOL silent)
{
	const UINT32 channels = self->in_channels;
	float *peaks = self->state, *rms = peaks + channels;
	for (UINT32 channel = 0; channel < channels; ++channel) {
		float peak = 0;
		double sum = 0;
		for (UINT32 index = 0; !silent && index < frames; ++index) {
			const float sample = in[index * channels + channel];
			peak = fabsf(sample) > peak ? fabsf(sample) : peak;
			sum += (double)sample * sample;
		}
		peaks[channel] = peak;
		rms[channel] = frames && !silent ? (float)sqrt(sum / frames) : 0;
	}
	if (out != in)
		memcpy(out, in, frames * channels * sizeof(float));
}

static void meter_reset(builtin *self) { memset(self->state, 0, self->in_channels * 2 * sizeof(float)); }

/* The levels go into the program's arrays only when they have the meter's channels. */
static void meter_read(builtin *self, void *parameters, UINT32 size)
{
	const levels *into = parameters;
	if (!into || size != sizeof *into || !self->state || into->channels != self->in_channels)
		return;
	const float *peaks = self->state;
	if (into->peaks)
		memcpy(into->peaks, peaks, into->channels * sizeof(float));
	if (into->rms)
		memcpy(into->rms, peaks + into->channels, into->channels * sizeof(float));
}

static const builtin_class volume_meter = {&clsid_volume_meter, XAPO_FLAG_CHANNELS_MUST_MATCH | XAPO_FLAG_FRAMERATE_MUST_MATCH |
	XAPO_FLAG_BITSPERSAMPLE_MUST_MATCH | XAPO_FLAG_BUFFERCOUNT_MUST_MATCH | XAPO_FLAG_INPLACE_SUPPORTED, sizeof(levels), FALSE,
	meter_formats, meter_lock, meter_process, NULL, meter_reset, NULL, NULL, meter_read};

HRESULT WINAPI CreateAudioVolumeMeter(IUnknown **out)
{
	return builtin_create(&volume_meter, NULL, out);
}
