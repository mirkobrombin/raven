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
