/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven sound effects component: dsdmo.dll, the media objects of DirectSound's effects.
 *
 * One object serves all of them: a table gives each its class, the interface of its parameters and what those are, and effects.c what it
 * does to the sounds. */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <mmreg.h>
#include <ocidl.h>
#include <mediaobj.h>
#include <mediaerr.h>
#include <uuids.h>
#include <dsound.h>
#include <string.h>
#include "effects.h"

/* The interfaces of medparam.h, whose methods the header of the compiler has in another order. */
DEFINE_GUID(parameters_face, 0x6d6cbb61, 0xa223, 0x44aa, 0x84, 0x2f, 0xa2, 0xf0, 0x67, 0x50, 0xbe, 0x6e);
DEFINE_GUID(parameter_info_face, 0x6d6cbb60, 0xa223, 0x44aa, 0x84, 0x2f, 0xa2, 0xf0, 0x67, 0x50, 0xbe, 0x6d);
DEFINE_GUID(reference_time, 0x93ad712b, 0xdaa0, 0x4ffe, 0xbc, 0x81, 0xb0, 0xce, 0x50, 0x0f, 0xcd, 0xd9);

enum parameter_type { WHOLE, REAL, SWITCH, CHOICE };

typedef struct {
	int type;
	DWORD caps;
	float least, most, usual;
	WCHAR unit[32], label[32];
} parameter_info;

typedef struct {
	enum parameter_type type;
	/* Where the structure of the effect keeps it. */
	BYTE place;
	float least, most, usual;
	const WCHAR *unit, *label;
} parameter;

typedef struct {
	const GUID *class_id, *face;
	DWORD count;
	parameter parameters[EFFECT_VALUES];
} description;

static const description descriptions[EFFECT_KINDS] = {
	[EFFECT_GARGLE] = {&GUID_DSFX_STANDARD_GARGLE, &IID_IDirectSoundFXGargle, 2, {
		{WHOLE, 0, 1, 1000, 20, L"Hz", L"Rate"},
		{CHOICE, 1, 0, 1, 0, L"", L"WaveShape"}}},
	[EFFECT_CHORUS] = {&GUID_DSFX_STANDARD_CHORUS, &IID_IDirectSoundFXChorus, 7, {
		{REAL, 0, 0, 100, 50, L"%", L"WetDryMix"},
		{REAL, 1, 0, 100, 10, L"", L"Depth"},
		{REAL, 3, 0, 10, 1.1f, L"Hz", L"Frequency"},
		{CHOICE, 4, 0, 1, 1, L"", L"WaveShape"},
		{WHOLE, 6, 0, 4, 3, L"", L"Phase"},
		{REAL, 2, -99, 99, 25, L"", L"Feedback"},
		{REAL, 5, 0, 20, 16, L"", L"Delay"}}},
	[EFFECT_FLANGER] = {&GUID_DSFX_STANDARD_FLANGER, &IID_IDirectSoundFXFlanger, 7, {
		{REAL, 0, 0, 100, 50, L"%", L"WetDryMix"},
		{CHOICE, 4, 0, 1, 1, L"", L"WaveShape"},
		{REAL, 3, 0, 10, .25f, L"Hz", L"Frequency"},
		{REAL, 1, 0, 100, 100, L"", L"Depth"},
		{WHOLE, 6, 0, 4, 2, L"", L"Phase"},
		{REAL, 2, -99, 99, -50, L"", L"Feedback"},
		{REAL, 5, 0, 4, 2, L"", L"Delay"}}},
	[EFFECT_ECHO] = {&GUID_DSFX_STANDARD_ECHO, &IID_IDirectSoundFXEcho, 5, {
		{REAL, 0, 0, 100, 50, L"", L"WetDryMix"},
		{REAL, 1, 0, 100, 50, L"", L"Feedback"},
		{REAL, 2, 1, 2000, 500, L"", L"LeftDelay"},
		{REAL, 3, 1, 2000, 500, L"", L"RightDelay"},
		{SWITCH, 4, 0, 1, 0, L"", L"PanDelay"}}},
	[EFFECT_DISTORTION] = {&GUID_DSFX_STANDARD_DISTORTION, &IID_IDirectSoundFXDistortion, 5, {
		{REAL, 0, -60, 0, -18, L"", L"Gain"},
		{REAL, 1, 0, 100, 15, L"", L"Edge"},
		{REAL, 4, 100, 8000, 8000, L"", L"PreLowpassCutoff"},
		{REAL, 2, 100, 8000, 2400, L"", L"PostEQCenterFrequency"},
		{REAL, 3, 100, 8000, 2400, L"", L"PostEQBandwidth"}}},
	[EFFECT_COMPRESSOR] = {&GUID_DSFX_STANDARD_COMPRESSOR, &IID_IDirectSoundFXCompressor, 6, {
		{REAL, 0, -60, 60, 0, L"", L"Gain"},
		{REAL, 1, .01f, 500, 10, L"", L"Attack"},
		{REAL, 2, 50, 3000, 200, L"", L"Release"},
		{REAL, 3, -60, 0, -20, L"", L"Threshold"},
		{REAL, 4, 1, 100, 3, L"", L"Ratio"},
		{REAL, 5, 0, 4, 4, L"", L"Predelay"}}},
	[EFFECT_EQUALIZER] = {&GUID_DSFX_STANDARD_PARAMEQ, &IID_IDirectSoundFXParamEq, 3, {
		{REAL, 0, 80, 16000, 8000, L"", L"Center"},
		{REAL, 1, 1, 36, 12, L"", L"Bandwidth"},
		{REAL, 2, -15, 15, 0, L"", L"Gain"}}},
	[EFFECT_ROOM] = {&GUID_DSFX_STANDARD_I3DL2REVERB, &IID_IDirectSoundFXI3DL2Reverb, 12, {
		{WHOLE, 0, -10000, 0, -1000, L"mB", L"Room"},
		{WHOLE, 1, -10000, 0, -100, L"mB", L"RoomHF"},
		{REAL, 2, 0, 10, 0, L"", L"RoomRolloffFactor"},
		{REAL, 3, .1f, 20, 1.49f, L"s", L"DecayTime"},
		{REAL, 4, .1f, 2, .83f, L"", L"DecayHFRatio"},
		{WHOLE, 5, -10000, 1000, -2602, L"mB", L"Reflections"},
		{REAL, 6, 0, .3f, .007f, L"s", L"ReflectionsDelay"},
		{WHOLE, 7, -10000, 2000, 200, L"mB", L"Reverb"},
		{REAL, 8, 0, .1f, .011f, L"s", L"ReverbDelay"},
		{REAL, 9, 0, 100, 100, L"%", L"Diffusion"},
		{REAL, 10, 0, 100, 100, L"%", L"Density"},
		{REAL, 11, 20, 20000, 5000, L"Hz", L"HFReference"}}},
	[EFFECT_WAVES] = {&GUID_DSFX_WAVES_REVERB, &IID_IDirectSoundFXWavesReverb, 4, {
		{REAL, 0, -96, 0, 0, L"dB", L"InGain"},
		{REAL, 1, -96, 0, 0, L"dB", L"ReverbMix"},
		{REAL, 2, .001f, 3000, 1000, L"ms", L"ReverbTime"},
		{REAL, 3, .001f, .999f, .001f, L"", L"HighFreqRTRatio"}}},
};

/* The faces of the object, each a pointer to its methods. */
enum { ITSELF, WHOLE_OBJECT, IN_PLACE, VALUES, INFO, SETTINGS, KEPT, PAGES, FACES };

typedef struct {
	const void *faces[FACES];
	LONG references;
	IUnknown *outer;
	const description *about;
	CRITICAL_SECTION lock;
	/* What the program set, in the structure of the effect, and the room and quality of the one that has them. */
	union { LONG whole; float real; } values[EFFECT_VALUES];
	DWORD preset;
	LONG quality;
	BOOL set[2], ready;
	WAVEFORMATEX formats[2];
	IMediaBuffer *given;
	DWORD read, given_flags;
	REFERENCE_TIME time, length;
	effect sound;
} object;

static volatile LONG objects;

static object *object_at(void *self, int face) { return (object *)((const void **)self - face); }

/* ---- the object itself, and the program's own around it ---- */
