/* SPDX-License-Identifier: MIT
 *
 * CreateFX and the effects of xapofx.h it makes by their classes: the equaliser, the mastering limiter, the reverb, which reverb.c
 * makes, and the echo. Each runs in place on frames of the channels it is given, at 22 to 48 kHz; initial data, where a program gives
 * it, goes to Initialize.
 */
#include "xaudio2_private.h"
#include <math.h>

#define PI 3.14159265358979

/* The classes of xapofx.h for XAudio2 2.8 and later; the reverb's is in reverb.c. */
static const GUID clsid_eq = {0xf5e01117, 0xd6c4, 0x485a, {0xa3, 0xf5, 0x69, 0x51, 0x96, 0xf3, 0xdb, 0xfa}};
static const GUID clsid_limiter = {0xc4137916, 0x2be1, 0x46fd, {0x85, 0x99, 0x44, 0x15, 0x36, 0xf4, 0x98, 0x56}};
static const GUID clsid_fx_reverb_class = {0x7d9aca56, 0xcb68, 0x4807, {0xb6, 0x32, 0xb1, 0x37, 0x35, 0x2e, 0x85, 0x96}};
static const GUID clsid_echo = {0x5039d740, 0xf736, 0x449a, {0x84, 0xd3, 0xa5, 0x62, 0x02, 0x55, 0x7b, 0x87}};

static BOOL fx_formats(UINT32 in, UINT32 out, UINT32 rate) { return in == out && in <= XAUDIO2_MAX_AUDIO_CHANNELS && rate >= 22000 && rate <= 48000; }

#define FX_FLAGS (XAPO_FLAG_CHANNELS_MUST_MATCH | XAPO_FLAG_FRAMERATE_MUST_MATCH | XAPO_FLAG_BITSPERSAMPLE_MUST_MATCH | \
	XAPO_FLAG_BUFFERCOUNT_MUST_MATCH | XAPO_FLAG_INPLACE_SUPPORTED)

/* FXEQ_PARAMETERS: four bands, each a centre frequency in hertz, a gain as a factor and a bandwidth in octaves. */
typedef struct eq_parameters {
	float centre[4], gain[4], bandwidth[4];
} eq_parameters;

static const eq_parameters eq_defaults = {{100, 800, 2000, 10000}, {1, 1, 1, 1}, {1, 1, 1, 1}};

static BOOL eq_valid(const builtin *self, const void *data)
{
	const eq_parameters *p = data;
	for (int band = 0; band < 4; ++band)
		if (!(p->centre[band] >= 20 && p->centre[band] <= 20000 && p->gain[band] >= 0.126f && p->gain[band] <= 7.94f &&
			p->bandwidth[band] >= 0.1f && p->bandwidth[band] <= 2))
			return FALSE;
	return TRUE;
}

/* A peaking filter for each band, its coefficients normalised (b0, b1, b2, a1, a2), then two values of state a band and channel. */
typedef struct eq_state {
	float coefficients[4][5];
	float history[];
} eq_state;

/* Each band as a peaking biquad: its gain at the centre frequency, falling to none an octave bandwidth across. */
static void eq_changed(builtin *self)
{
	const eq_parameters *p = self->parameters;
	eq_state *state = self->state;
	for (int band = 0; band < 4; ++band) {
		const double w0 = 2 * PI * p->centre[band] / self->rate, amplitude = sqrt(p->gain[band]);
		const double x = log(2) / 2 * p->bandwidth[band] * w0 / sin(w0);
		const double alpha = sin(w0) * (exp(x) - exp(-x)) / 2, a0 = 1 + alpha / amplitude;
		float *c = state->coefficients[band];
		c[0] = (float)((1 + alpha * amplitude) / a0);
		c[1] = c[3] = (float)(-2 * cos(w0) / a0);
		c[2] = (float)((1 - alpha * amplitude) / a0);
		c[4] = (float)((1 - alpha / amplitude) / a0);
	}
}

static HRESULT eq_lock(builtin *self)
{
	if (!(self->state = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(eq_state) + self->in_channels * 4 * 2 * sizeof(float))))
		return E_OUTOFMEMORY;
	eq_changed(self);
	return S_OK;
}

/* The bands one after another, each in its transposed direct form II. */
static void eq_process(builtin *self, const float *in, float *out, UINT32 frames, BOOL silent)
{
	eq_state *state = self->state;
	const UINT32 channels = self->in_channels;
	for (UINT32 index = 0; index < frames * channels; ++index) {
		float sample = silent ? 0 : in[index];
		for (int band = 0; band < 4; ++band) {
			const float *c = state->coefficients[band];
			float *z = state->history + ((index % channels) * 4 + band) * 2;
			const float result = c[0] * sample + z[0];
			z[0] = c[1] * sample - c[3] * result + z[1];
			z[1] = c[2] * sample - c[4] * result;
			sample = result;
		}
		out[index] = sample;
	}
}

static void eq_reset(builtin *self) { memset(((eq_state *)self->state)->history, 0, self->in_channels * 4 * 2 * sizeof(float)); }

static const builtin_class equaliser = {&clsid_eq, FX_FLAGS, sizeof(eq_parameters), FALSE, fx_formats, eq_lock, eq_process, NULL,
	eq_reset, eq_valid, eq_changed, NULL};

/* FXMASTERINGLIMITER_PARAMETERS: how fast it lets go, from 1 to 20, and its loudness, from 1 to 1800 with 1000 the input's own. */
typedef struct limiter_parameters {
	UINT32 release, loudness;
} limiter_parameters;

static const limiter_parameters limiter_defaults = {6, 1000};

static BOOL limiter_valid(const builtin *self, const void *data)
{
	const limiter_parameters *p = data;
	return p->release >= 1 && p->release <= 20 && p->loudness >= 1 && p->loudness <= 1800;
}

/* The gain it applies now, and how much of the way back to none it comes each frame. */
typedef struct limiter_state {
	float gain, recovery;
} limiter_state;

/* It lets go over ten milliseconds a step of release. */
static void limiter_changed(builtin *self)
{
	limiter_state *state = self->state;
	state->recovery = 1 - (float)exp(-1000.0 / (10.0 * ((limiter_parameters *)self->parameters)->release * self->rate));
}

static HRESULT limiter_lock(builtin *self)
{
	if (!(self->state = HeapAlloc(GetProcessHeap(), 0, sizeof(limiter_state))))
		return E_OUTOFMEMORY;
	((limiter_state *)self->state)->gain = 1;
	limiter_changed(self);
	return S_OK;
}

/* The input made as loud as asked, then held under full scale: a frame that would pass it lowers the gain at once to fit, and the gain
 * recovers towards none as the release says. */
static void limiter_process(builtin *self, const float *in, float *out, UINT32 frames, BOOL silent)
{
	limiter_state *state = self->state;
	const UINT32 channels = self->in_channels;
	const float loudness = ((limiter_parameters *)self->parameters)->loudness / 1000.0f, ceiling = 0.999f;
	for (UINT32 index = 0; index < frames; ++index) {
		float peak = 0;
		for (UINT32 channel = 0; channel < channels; ++channel) {
			const float sample = silent ? 0 : fabsf(in[index * channels + channel]) * loudness;
			peak = sample > peak ? sample : peak;
		}
		state->gain += state->recovery * (1 - state->gain);
		if (peak * state->gain > ceiling)
			state->gain = ceiling / peak;
		for (UINT32 channel = 0; channel < channels; ++channel)
			out[index * channels + channel] = silent ? 0 : in[index * channels + channel] * loudness * state->gain;
	}
}

static void limiter_reset(builtin *self) { ((limiter_state *)self->state)->gain = 1; }

static const builtin_class limiter = {&clsid_limiter, FX_FLAGS, sizeof(limiter_parameters), FALSE, fx_formats, limiter_lock,
	limiter_process, NULL, limiter_reset, limiter_valid, limiter_changed, NULL};
