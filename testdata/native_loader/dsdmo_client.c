/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The effects of DirectSound: what their objects tell of themselves and their parameters, which types they take, what they make of sounds, and the
 * effects of a buffer. */
#define COBJMACROS
#define CINTERFACE
#define INITGUID
#include <windows.h>
#include <mmreg.h>
#include <objbase.h>
#include <mediaobj.h>
#include <mediaerr.h>
#include <medparam.h>
#include <uuids.h>
#include <dsound.h>
#ifndef SHOW_LINES
#include "dsdmo_answers.inc"
#endif
#include "dsdmo_sounds.inc"
#include "measured_lines.h"

enum { FRAMES = 4000, RATE = 44100 };

static const struct {
	const char *name;
	const GUID *id, *face;
} effects[] = {
	{"gargle", &GUID_DSFX_STANDARD_GARGLE, &IID_IDirectSoundFXGargle},
	{"chorus", &GUID_DSFX_STANDARD_CHORUS, &IID_IDirectSoundFXChorus},
	{"flanger", &GUID_DSFX_STANDARD_FLANGER, &IID_IDirectSoundFXFlanger},
	{"echo", &GUID_DSFX_STANDARD_ECHO, &IID_IDirectSoundFXEcho},
	{"distortion", &GUID_DSFX_STANDARD_DISTORTION, &IID_IDirectSoundFXDistortion},
	{"compressor", &GUID_DSFX_STANDARD_COMPRESSOR, &IID_IDirectSoundFXCompressor},
	{"equalizer", &GUID_DSFX_STANDARD_PARAMEQ, &IID_IDirectSoundFXParamEq},
	{"waves", &GUID_DSFX_WAVES_REVERB, &IID_IDirectSoundFXWavesReverb},
};
enum { GARGLE, CHORUS, FLANGER, ECHO, DISTORTION, COMPRESSOR, EQUALIZER, WAVES };

/* The interface all the effects have in common, whatever their parameters are. */
typedef struct settings {
	struct {
		HRESULT (WINAPI *query)(struct settings *, REFIID, void **);
		ULONG (WINAPI *reference)(struct settings *);
		ULONG (WINAPI *release)(struct settings *);
		HRESULT (WINAPI *set)(struct settings *, const void *);
		HRESULT (WINAPI *get)(struct settings *, void *);
	} *table;
} settings;

/* IMediaParams, whose methods the header of the compiler has in another order. */
typedef struct values {
	struct {
		HRESULT (WINAPI *query)(struct values *, REFIID, void **);
		ULONG (WINAPI *reference)(struct values *);
		ULONG (WINAPI *release)(struct values *);
		HRESULT (WINAPI *get)(struct values *, DWORD, float *);
		HRESULT (WINAPI *set)(struct values *, DWORD, float);
	} *table;
} values;

static UINT bits_of(float number)
{
	union { float number; UINT bits; } both = {number};
	return both.bits;
}

static DMO_MEDIA_TYPE type_of(WAVEFORMATEX *format, WORD tag, WORD channels, DWORD rate, WORD depth)
{
	*format = (WAVEFORMATEX){tag, channels, rate, rate * channels * depth / 8, (WORD)(channels * depth / 8), depth, 0};
	return (DMO_MEDIA_TYPE){MEDIATYPE_Audio, tag == WAVE_FORMAT_PCM ? MEDIASUBTYPE_PCM : MEDIASUBTYPE_IEEE_FLOAT, TRUE, FALSE, format->nBlockAlign,
		FORMAT_WaveFormatEx, NULL, sizeof *format, (BYTE *)format};
}

static IMediaObject *effect_made(int kind, WORD channels, WORD depth)
{
	WAVEFORMATEX format;
	const DMO_MEDIA_TYPE type = type_of(&format, depth == 32 ? WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM, channels, RATE, depth);
	IMediaObject *object = NULL;
	CoCreateInstance(effects[kind].id, NULL, CLSCTX_INPROC_SERVER, &IID_IMediaObject, (void **)&object);
	IMediaObject_SetInputType(object, 0, &type, 0);
	IMediaObject_SetOutputType(object, 0, &type, 0);
	return object;
}
