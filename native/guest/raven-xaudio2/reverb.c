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
#include <stddef.h>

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

/* The parameters before 2.9 have no delay for the side channels, and those before 2.8 no switch for the late field either. */
#define BEFORE_SIDE offsetof(reverb_parameters, side_delay)
#define AFTER_SIDE (sizeof(reverb_parameters) - offsetof(reverb_parameters, position_left))

static BOOL reverb_convert(void *own, void *earlier, UINT32 size, BOOL back)
{
	reverb_parameters *into = own;
	BYTE *given = earlier;
	if (size != BEFORE_SIDE + AFTER_SIDE && size != BEFORE_SIDE + AFTER_SIDE - sizeof(BOOL))
		return FALSE;
	if (back) {
		memcpy(given, into, BEFORE_SIDE);
		memcpy(given + BEFORE_SIDE, &into->position_left, size - BEFORE_SIDE);
		return TRUE;
	}
	*into = defaults;
	memcpy(into, given, BEFORE_SIDE);
	memcpy(&into->position_left, given + BEFORE_SIDE, size - BEFORE_SIDE);
	return TRUE;
}

/* The ranges xaudio2fx.h gives for each parameter. */
static BOOL reverb_valid(const builtin *self, const void *data)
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
static void reverb_apply(builtin *self, const reverb_parameters *p)
{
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

static void reverb_changed(builtin *self) { reverb_apply(self, self->parameters); }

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
	self->class->changed(self);
	return S_OK;
}

static float line_read(const line *each, UINT32 back) { return each->data[(each->at + each->size - back % each->size) % each->size]; }

static void line_write(line *each, float sample)
{
	each->data[each->at] = sample;
	each->at = (each->at + 1) % each->size;
}

/* A Schroeder all-pass filter over a line, as diffuse as its coefficient. */
static float allpass(line *each, float sample, float coefficient)
{
	const float delayed = line_read(each, each->length);
	const float into = sample + coefficient * delayed;
	line_write(each, into);
	return delayed - coefficient * into;
}

static void reverb_process(builtin *self, const float *in, float *out, UINT32 frames, BOOL silent)
{
	reverb_state *state = self->state;
	const UINT32 from = self->in_channels, to = self->out_channels;
	for (UINT32 index = 0; index < frames; ++index) {
		const float *frame = in + index * from;
		float *into = out + index * to;
		const float left = silent ? 0 : frame[0], right = silent ? 0 : frame[from - 1];
		/* The room filter: a low-pass at its frequency, the rest scaled by its high-frequency gain, all by its main gain. */
		const float mono = (left + right) / 2;
		state->room += state->room_coefficient * (mono - state->room);
		line_write(&state->input, state->room_main * (state->room + state->room_hf * (mono - state->room)));
		float early = 0;
		for (UINT32 tap = 0; tap < 4; ++tap)
			early += (tap & 1 ? -1 : 1) * line_read(&state->input, state->early_at + (UINT32)(tap * state->early_spread));
		early = allpass(state->allpasses + 1, allpass(state->allpasses, early * state->early_gain, state->early_diffusion),
			state->early_diffusion);
		float late = allpass(state->allpasses + 3, allpass(state->allpasses + 2, line_read(&state->input, state->late_at),
			state->late_diffusion), state->late_diffusion);
		float outputs[LINES], sum = 0;
		for (int each = 0; each < LINES; ++each) {
			outputs[each] = line_read(state->lines + each, state->lines[each].length) * state->line_gain[each];
			state->damping[each] += state->damping_coefficient * (outputs[each] - state->damping[each]);
			outputs[each] = state->damping[each];
			sum += outputs[each];
		}
		float sides[2] = {0, 0};
		for (int each = 0; each < LINES; ++each) {
			line_write(state->lines + each, outputs[each] - sum * 2 / LINES + late / 2);
			sides[each & 1] += (each & 2 ? -1 : 1) * outputs[each];
		}
		/* The late field's low and high bands around the EQ cutoffs, each with its gain. */
		for (int side = 0; side < 2; ++side) {
			state->low[side] += state->low_coefficient * (sides[side] - state->low[side]);
			state->high[side] += state->high_coefficient * (sides[side] - state->high[side]);
			sides[side] = state->late_gain * (state->low_gain * state->low[side] + (state->high[side] - state->low[side]) +
				state->high_gain * (sides[side] - state->high[side])) + early;
		}
		const float wet = state->wet, dry = 1 - wet;
		if (to == 1) {
			into[0] = dry * left + wet * (sides[0] + sides[1]) / 2;
			continue;
		}
		into[0] = dry * left + wet * sides[0];
		into[1] = dry * right + wet * sides[1];
		if (to == 6) {
			into[2] = into[3] = 0;
			for (int side = 0; side < 2; ++side) {
				into[4 + side] = wet * line_read(state->rear + side, state->rear[side].length);
				line_write(state->rear + side, sides[side]);
			}
		}
	}
}

static void reverb_reset(builtin *self)
{
	reverb_state *state = self->state;
	line *lines[] = {&state->input, state->lines, state->allpasses, state->rear};
	const UINT32 counts[] = {1, LINES, ALLPASSES, 2};
	for (int kind = 0; kind < 4; ++kind)
		for (UINT32 index = 0; index < counts[kind]; ++index)
			memset(lines[kind][index].data, 0, lines[kind][index].size * sizeof(float));
	state->room = 0;
	memset(state->damping, 0, sizeof state->damping);
	memset(state->low, 0, sizeof state->low);
	memset(state->high, 0, sizeof state->high);
}

static const builtin_class reverb = {&clsid_reverb, XAPO_FLAG_FRAMERATE_MUST_MATCH | XAPO_FLAG_BITSPERSAMPLE_MUST_MATCH |
	XAPO_FLAG_BUFFERCOUNT_MUST_MATCH | XAPO_FLAG_INPLACE_SUPPORTED, sizeof(reverb_parameters), TRUE, reverb_formats, reverb_lock,
	reverb_process, NULL, reverb_reset, reverb_valid, reverb_changed, NULL, reverb_convert};

HRESULT WINAPI CreateAudioReverb(IUnknown **out)
{
	return builtin_create(&reverb, &defaults, out);
}

/* xapofx.h's reverb, FXREVERB_PARAMETERS: its diffusion and room size, each from nothing to one, run as the reverb above with the
 * early and late diffusion and the room size they give and its other parameters at their defaults, one or two channels in and out. */
typedef struct fx_reverb_parameters {
	float diffusion, room_size;
} fx_reverb_parameters;

static const GUID clsid_fx_reverb = {0x7d9aca56, 0xcb68, 0x4807, {0xb6, 0x32, 0xb1, 0x37, 0x35, 0x2e, 0x85, 0x96}};
static const fx_reverb_parameters fx_defaults = {0.9f, 0.6f};

static BOOL fx_reverb_valid(const builtin *self, const void *data)
{
	const fx_reverb_parameters *p = data;
	return p->diffusion >= 0 && p->diffusion <= 1 && p->room_size >= 0.0001f && p->room_size <= 1;
}

static BOOL fx_reverb_formats(UINT32 in, UINT32 out, UINT32 rate) { return in == out && in <= 2 && rate >= 22000 && rate <= 48000; }

static void fx_reverb_changed(builtin *self)
{
	const fx_reverb_parameters *p = self->parameters;
	reverb_parameters given = defaults;
	given.early_diffusion = given.late_diffusion = (BYTE)(p->diffusion * 15 + 0.5f);
	given.room_size = p->room_size * 100 < 1 ? 1 : p->room_size * 100;
	reverb_apply(self, &given);
}

static const builtin_class fx_reverb = {&clsid_fx_reverb, XAPO_FLAG_CHANNELS_MUST_MATCH | XAPO_FLAG_FRAMERATE_MUST_MATCH |
	XAPO_FLAG_BITSPERSAMPLE_MUST_MATCH | XAPO_FLAG_BUFFERCOUNT_MUST_MATCH | XAPO_FLAG_INPLACE_SUPPORTED, sizeof(fx_reverb_parameters),
	TRUE, fx_reverb_formats, reverb_lock, reverb_process, NULL, reverb_reset, fx_reverb_valid, fx_reverb_changed, NULL};

HRESULT fx_reverb_create(IUnknown **out)
{
	return builtin_create(&fx_reverb, &fx_defaults, out);
}
