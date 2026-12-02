// The parameters of XAudio2's own effects as xaudio2fx.h and xapofx.h declare them, packed as they pack them, which the mingw-w64
// headers lack, and the classes CreateFX makes.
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

// FXEQ_PARAMETERS: four bands, each a centre frequency, a gain as a factor and a bandwidth in octaves.
typedef struct eq_parameters {
	float centre[4], gain[4], bandwidth[4];
} eq_parameters;

// FXMASTERINGLIMITER_PARAMETERS, FXREVERB_PARAMETERS, FXECHO_PARAMETERS and FXECHO_INITDATA.
typedef struct limiter_parameters {
	UINT32 release, loudness;
} limiter_parameters;
typedef struct fx_reverb_parameters {
	float diffusion, room_size;
} fx_reverb_parameters;
typedef struct echo_parameters {
	float wet_dry_mix, feedback, delay;
} echo_parameters;
typedef struct echo_initial {
	float max_delay;
} echo_initial;
#pragma pack(pop)

static const GUID clsid_eq = {0xf5e01117, 0xd6c4, 0x485a, {0xa3, 0xf5, 0x69, 0x51, 0x96, 0xf3, 0xdb, 0xfa}};
static const GUID clsid_limiter = {0xc4137916, 0x2be1, 0x46fd, {0x85, 0x99, 0x44, 0x15, 0x36, 0xf4, 0x98, 0x56}};
static const GUID clsid_fx_reverb = {0x7d9aca56, 0xcb68, 0x4807, {0xb6, 0x32, 0xb1, 0x37, 0x35, 0x2e, 0x85, 0x96}};
static const GUID clsid_echo = {0x5039d740, 0xf736, 0x449a, {0x84, 0xd3, 0xa5, 0x62, 0x02, 0x55, 0x7b, 0x87}};
