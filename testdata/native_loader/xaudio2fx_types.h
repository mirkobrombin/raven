// The parameters of XAudio2's own effects as xaudio2fx.h declares them, packed as it packs them, which the mingw-w64 headers lack.
#pragma once

#include <windows.h>

#pragma pack(push, 1)
// XAUDIO2FX_VOLUMEMETER_LEVELS: arrays of the program's own, one value a channel.
typedef struct levels {
	float *peaks, *rms;
	UINT32 channels;
} levels;

// XAUDIO2FX_REVERB_PARAMETERS of XAudio2 2.9.
typedef struct reverb_parameters {
	float wet_dry_mix;
	UINT32 reflections_delay;
	BYTE reverb_delay, rear_delay, side_delay, position_left, position_right, matrix_left, matrix_right, early_diffusion, late_diffusion,
		low_eq_gain, low_eq_cutoff, high_eq_gain, high_eq_cutoff;
	float room_filter_frequency, room_filter_main, room_filter_hf, reflections_gain, reverb_gain, decay_time, density, room_size;
	BOOL disable_late_field;
} reverb_parameters;
#pragma pack(pop)
