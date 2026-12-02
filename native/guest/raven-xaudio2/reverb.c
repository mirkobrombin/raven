/* SPDX-License-Identifier: MIT
 *
 * XAudio2's reverb, CreateAudioReverb. Its input, the average of its one or two channels, goes through the room filter and a delay line
 * as long as the longest delays allow. Early reflections are taps of that line from ReflectionsDelay on, spread by the room size and
 * smeared by two all-pass filters as diffuse as EarlyDiffusion says; the late field starts ReverbDelay after them, through two more
 * all-pass filters, into eight delay lines that feed one another through a Householder matrix, each losing what makes it fall by 60 dB in
 * DecayTime and its high frequencies more as HighEQGain drops below 8. The left and right outputs take alternate lines with opposite
 * signs, the rear ones of six channels the same RearDelay later; the low and high EQ gains shape the late field around their cutoffs.
 * WetDryMix mixes that with the input, given to the front channels as it came.
 */
#include "xaudio2_private.h"
#include <math.h>

#pragma pack(push, 1)
typedef struct reverb_parameters {
	float wet_dry_mix;
	UINT32 reflections_delay;
	BYTE reverb_delay, rear_delay, side_delay, position_left, position_right, matrix_left, matrix_right, early_diffusion, late_diffusion,
		low_eq_gain, low_eq_cutoff, high_eq_gain, high_eq_cutoff;
	float room_filter_frequency, room_filter_main, room_filter_hf, reflections_gain, reverb_gain, decay_time, density, room_size;
	BOOL disable_late_field;
} reverb_parameters;
#pragma pack(pop)

/* {c2633b16-471b-4498-b8c5-4f0959e2ec09}, the class the reverb registers. */
static const GUID clsid_reverb = {0xc2633b16, 0x471b, 0x4498, {0xb8, 0xc5, 0x4f, 0x09, 0x59, 0xe2, 0xec, 0x09}};

static const reverb_parameters defaults = {100, 5, 5, 5, 5, 6, 6, 27, 27, 8, 8, 8, 4, 8, 4, 5000, 0, 0, 0, 0, 1, 100, 100, FALSE};

/* The ranges xaudio2fx.h gives for each parameter. */
static BOOL reverb_valid(const void *data)
{
	const reverb_parameters *p = data;
	return p->wet_dry_mix >= 0 && p->wet_dry_mix <= 100 && p->reflections_delay <= 300 && p->reverb_delay <= 85 && p->rear_delay <= 5 &&
		p->side_delay <= 5 && p->position_left <= 30 && p->position_right <= 30 && p->matrix_left <= 30 && p->matrix_right <= 30 &&
		p->early_diffusion <= 15 && p->late_diffusion <= 15 && p->low_eq_gain <= 12 && p->low_eq_cutoff <= 9 && p->high_eq_gain <= 8 &&
		p->high_eq_cutoff <= 14 && p->room_filter_frequency >= 20 && p->room_filter_frequency <= 20000 && p->room_filter_main >= -100 &&
		p->room_filter_main <= 0 && p->room_filter_hf >= -100 && p->room_filter_hf <= 0 && p->reflections_gain >= -100 &&
		p->reflections_gain <= 20 && p->reverb_gain >= -100 && p->reverb_gain <= 20 && p->decay_time >= 0.1f && p->density >= 0 &&
		p->density <= 100 && p->room_size >= 1 && p->room_size <= 100 && p->disable_late_field <= 1;
}

/* One or two channels in at 20 to 48 kHz; out one for one, or two, or six. */
static BOOL reverb_formats(UINT32 in, UINT32 out, UINT32 rate)
{
	return (in == 1 || in == 2) && (out == 2 || out == 6 || (out == 1 && in == 1)) && rate >= 20000 && rate <= 48000;
}

#define LINES 8
#define ALLPASSES 4

/* The late field's line lengths for the largest room, in milliseconds, apart enough that their echoes do not line up. */
static const float line_ms[LINES] = {29.7f, 37.1f, 41.1f, 43.7f, 47.9f, 53.3f, 59.1f, 61.7f};
/* The all-pass filters' lengths, two for the early reflections and two for the late field. */
static const float allpass_ms[ALLPASSES] = {4.7f, 3.1f, 6.3f, 8.9f};

typedef struct line {
	float *data;
	UINT32 size, length, at;
} line;

/* What the reverb keeps between passes: its delay lines, their lengths for the room it is in, filter states and the gains the
 * parameters give. */
typedef struct reverb_state {
	line input, lines[LINES], allpasses[ALLPASSES], rear[2];
	float room, damping[LINES], low[2], high[2];
	float room_main, room_hf, room_coefficient, line_gain[LINES], damping_coefficient, low_coefficient, high_coefficient, low_gain,
		high_gain, early_gain, late_gain, early_spread, early_diffusion, late_diffusion, wet;
	UINT32 early_at, late_at;
} reverb_state;

static UINT32 frames_of(float milliseconds, UINT32 rate) { return (UINT32)(milliseconds * rate / 1000) + 1; }
static float from_db(float db) { return (float)pow(10, db / 20); }
static float one_pole(float hertz, UINT32 rate) { return 1 - (float)exp(-2 * 3.14159265358979 * hertz / rate); }

/* Every gain and length the parameters give at the locked rate; the lines keep their sizes, so a smaller room uses less of them. */
static void reverb_changed(builtin *self)
{
	const reverb_parameters *p = self->parameters;
	reverb_state *state = self->state;
	const UINT32 rate = self->rate;
	const float room = 0.25f + 0.75f * p->room_size / 100;
	state->room_main = from_db(p->room_filter_main);
	state->room_hf = from_db(p->room_filter_hf);
	state->room_coefficient = one_pole(p->room_filter_frequency, rate);
	state->early_at = frames_of((float)p->reflections_delay, rate);
	state->late_at = state->early_at + frames_of(p->reverb_delay, rate);
	state->early_spread = 7 * room * rate / 1000;
	state->early_gain = from_db(p->reflections_gain) / 4;
	state->late_gain = p->disable_late_field ? 0 : from_db(p->reverb_gain) / 4;
	state->early_diffusion = 0.2f + 0.5f * p->early_diffusion / 15;
	state->late_diffusion = (0.2f + 0.5f * p->late_diffusion / 15) * (0.5f + 0.5f * p->density / 100);
	state->damping_coefficient = p->high_eq_gain >= 8 ? 1 : one_pole(1000 + 500.0f * p->high_eq_cutoff, rate) *
		(0.5f + 0.5f * p->high_eq_gain / 8);
	state->low_coefficient = one_pole(50 + 50.0f * p->low_eq_cutoff, rate);
	state->high_coefficient = one_pole(1000 + 500.0f * p->high_eq_cutoff, rate);
	state->low_gain = from_db(p->low_eq_gain - 8.0f);
	state->high_gain = from_db(p->high_eq_gain - 8.0f);
	state->wet = p->wet_dry_mix / 100;
	for (int index = 0; index < LINES; ++index) {
		line *each = state->lines + index;
		each->length = frames_of(line_ms[index] * room, rate);
		each->length = each->length > each->size ? each->size : each->length;
		state->line_gain[index] = (float)pow(10, -3.0 * each->length / (p->decay_time * rate));
	}
	for (int index = 0; index < 2; ++index)
		state->rear[index].length = frames_of(p->rear_delay, rate);
}

/* The state and all its lines in one block, each line as long as the largest room or the longest delays need. */
static HRESULT reverb_lock(builtin *self)
{
	const UINT32 rate = self->rate;
	UINT32 sizes[1 + LINES + ALLPASSES + 2], total = 0, count = 0;
	sizes[count++] = frames_of(300 + 85 + 7 * 4 + 1, rate);
	for (int index = 0; index < LINES; ++index)
		sizes[count++] = frames_of(line_ms[index], rate);
	for (int index = 0; index < ALLPASSES; ++index)
		sizes[count++] = frames_of(allpass_ms[index], rate);
	sizes[count++] = frames_of(5, rate);
	sizes[count++] = frames_of(5, rate);
	for (UINT32 index = 0; index < count; ++index)
		total += sizes[index];
	reverb_state *state = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *state + total * sizeof(float));
	if (!(self->state = state))
		return E_OUTOFMEMORY;
	line *lines[1 + LINES + ALLPASSES + 2] = {&state->input};
	for (int index = 0; index < LINES; ++index)
		lines[1 + index] = state->lines + index;
	for (int index = 0; index < ALLPASSES; ++index)
		lines[1 + LINES + index] = state->allpasses + index;
	lines[1 + LINES + ALLPASSES] = state->rear, lines[2 + LINES + ALLPASSES] = state->rear + 1;
	float *data = (float *)(state + 1);
	for (UINT32 index = 0; index < count; ++index) {
		lines[index]->data = data;
		lines[index]->size = lines[index]->length = sizes[index];
		data += sizes[index];
	}
	reverb_changed(self);
	return S_OK;
}
