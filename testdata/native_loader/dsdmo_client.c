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

static void show_parameters(IMediaObject *object)
{
	IMediaParamInfo *info;
	values *numbers;
	DWORD count = 0;
	IMediaObject_QueryInterface(object, &IID_IMediaParamInfo, (void **)&info);
	IMediaObject_QueryInterface(object, &IID_IMediaParams, (void **)&numbers);
	HRESULT status = IMediaParamInfo_GetParamCount(info, &count);
	note("parameters %08lx %lu\n", status, count);
	for (DWORD index = 0; index <= count; ++index) {
		MP_PARAMINFO about;
		float number = 0;
		memset(&about, 0, sizeof about);
		status = IMediaParamInfo_GetParamInfo(info, index, &about);
		const HRESULT read = numbers->table->get(numbers, index, &number);
		note("%lu", index);
		note(" %08lx", status);
		note(" %d", about.mpType);
		note(" %lx", about.mopCaps);
		note(" %08x", bits_of(about.mpdMinValue));
		note(" %08x", bits_of(about.mpdMaxValue));
		note(" %08x", bits_of(about.mpdNeutralValue));
		note(" [%ls", about.szUnitText);
		note("] [%ls", about.szLabel);
		note("] is %08lx", read);
		note(" %08x", bits_of(number));
		note("\n");
	}
	GUID format = {0};
	MP_TIMEDATA data = 7;
	status = IMediaParamInfo_GetNumTimeFormats(info, &count);
	note("times %08lx %lu", status, count);
	status = IMediaParamInfo_GetCurrentTimeFormat(info, &format, &data);
	note(" %08lx %08lx %lu\n", status, format.Data1, data);
	numbers->table->release(numbers);
	IMediaParamInfo_Release(info);
}

static void show_types(IMediaObject *object)
{
	WAVEFORMATEX format;
	DMO_MEDIA_TYPE type;
	DWORD in, out, size, ahead, alignment;
	REFERENCE_TIME latency;
	HRESULT status = IMediaObject_GetStreamCount(object, &in, &out);
	note("streams %08lx %lu %lu\n", status, in, out);
	status = IMediaObject_GetInputStreamInfo(object, 0, &in);
	note("about %08lx", status);
	note(" %lx", in);
	note(" %08lx", IMediaObject_GetInputStreamInfo(object, 1, &in));
	note("\n");
	status = IMediaObject_GetInputType(object, 0, 0, &type);
	if (status == S_OK) {
		const WAVEFORMATEX *const told = (const WAVEFORMATEX *)type.pbFormat;
		note("type %08lx %d %u %lu %u\n", type.subtype.Data1, told->wFormatTag, told->nChannels, told->nSamplesPerSec, told->wBitsPerSample);
		CoTaskMemFree(type.pbFormat);
	}
	note("next %08lx", IMediaObject_GetInputType(object, 0, 1, &type));
	note(" now %08lx", IMediaObject_GetInputCurrentType(object, 0, &type));
	note(" size %08lx", IMediaObject_GetInputSizeInfo(object, 0, &size, &ahead, &alignment));
	note("\n");
	static const struct {
		WORD tag, channels, depth;
		DWORD rate;
	} formats[] = {{1, 2, 16, 44100}, {1, 1, 16, 8000}, {1, 1, 24, 44100}, {3, 1, 32, 48000}, {1, 3, 16, 44100}, {1, 2, 16, 96000}};
	for (int each = 0; each < ARRAYSIZE(formats); ++each) {
		type = type_of(&format, formats[each].tag, formats[each].channels, formats[each].rate, formats[each].depth);
		status = IMediaObject_SetInputType(object, 0, &type, 0);
		note("takes %d %08lx", each, status);
		if (status == S_OK) {
			format.nChannels = 3 - format.nChannels;
			format.nBlockAlign = format.nChannels * format.wBitsPerSample / 8;
			format.nAvgBytesPerSec = format.nBlockAlign * format.nSamplesPerSec;
			status = IMediaObject_SetOutputType(object, 0, &type, 0);
			note(" other %08lx", status);
			type = type_of(&format, formats[each].tag, formats[each].channels, formats[each].rate, formats[each].depth);
			status = IMediaObject_SetOutputType(object, 0, &type, 0);
			note(" same %08lx", status);
			status = IMediaObject_GetInputSizeInfo(object, 0, &size, &ahead, &alignment);
			note(" size %08lx %lu %lu %lu", status, size, ahead, alignment);
			IMediaObject_SetInputType(object, 0, NULL, DMO_SET_TYPEF_CLEAR);
			IMediaObject_SetOutputType(object, 0, NULL, DMO_SET_TYPEF_CLEAR);
		}
		note("\n");
	}
	note("latency %08lx\n", IMediaObject_GetInputMaxLatency(object, 0, &latency));
}
