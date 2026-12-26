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

static void show_settings(int kind)
{
	static const DWORD sizes[] = {2, 7, 7, 5, 5, 6, 3, 4};
	IMediaObject *const object = effect_made(kind, 2, 16);
	settings *face;
	DWORD numbers[12] = {0};
	IMediaObject_QueryInterface(object, effects[kind].face, (void **)&face);
	HRESULT status = face->table->get(face, numbers);
	note("all %08lx", status);
	for (DWORD each = 0; each < sizes[kind]; ++each)
		note(" %08lx", numbers[each]);
	note("\n");
	status = face->table->set(face, numbers);
	note("again %08lx", status);
	memset(numbers, 0x7f, sizeof numbers);
	status = face->table->set(face, numbers);
	note(" wrong %08lx\n", status);
	face->table->release(face);
	IMediaObject_Release(object);
}

/* Both channels go up, each at its own speed, and start again. The sounds are given in pieces. */
static void check_sounds(int kind, const void *asked, WORD channels, WORD depth, int allowed, const int (*expected)[3], int count)
{
	static short data[FRAMES * 2];
	BYTE *const bytes = (BYTE *)data;
	IMediaObject *const object = effect_made(kind, channels, depth);
	IMediaObjectInPlace *in_place;
	settings *face;
	IMediaObject_QueryInterface(object, &IID_IMediaObjectInPlace, (void **)&in_place);
	IMediaObject_QueryInterface(object, effects[kind].face, (void **)&face);
	HRESULT status = asked ? face->table->set(face, asked) : S_OK;
	for (int frame = 0; frame < FRAMES; ++frame)
		for (int channel = 0; channel < channels; ++channel) {
			const int sound = frame * (channel ? 211 : 97) % 60000 - 30000;
			if (depth == 16)
				data[frame * channels + channel] = (short)sound;
			else
				bytes[frame * channels + channel] = (BYTE)(128 + sound / 256);
		}
	const DWORD piece = 500 * channels * depth / 8;
	for (int each = 0; each < FRAMES / 500 && status == S_OK; ++each)
		status = IMediaObjectInPlace_Process(in_place, piece, bytes + each * piece, 0, 0);
	int wrong = 0;
	for (int each = 0; each < count; ++each)
		for (int channel = 0; channel < channels; ++channel) {
			const int at = expected[each][0] * channels + channel, found = depth == 16 ? data[at] : bytes[at];
			const int apart = found - expected[each][1 + channel];
			if (apart > allowed || apart < -allowed) {
				if (!wrong++)
					note("frame %d channel %d: %d not %d ", expected[each][0], channel, found, expected[each][1 + channel]);
			}
		}
	note("sounds %s %d bits %08lx, %d wrong\n", effects[kind].name, depth, status, wrong);
	face->table->release(face);
	IMediaObjectInPlace_Release(in_place);
	IMediaObject_Release(object);
}

static void show_sounds(void)
{
	static const DSFXEcho echo = {50, 50, 10, 20, 0};
	static const DSFXChorus chorus = {50, 10, 25, 1.1f, 1, 16, 3};
	static const DSFXParamEq equalizer = {1000, 12, 6};
	static const DSFXGargle gargle = {20, 0};
	check_sounds(ECHO, &echo, 2, 16, 3, effect_sounds, 60);
	check_sounds(ECHO, &echo, 1, 8, 3, effect_sounds + 60, 60);
	check_sounds(CHORUS, &chorus, 2, 16, 4, effect_sounds + 120, 60);
	check_sounds(CHORUS, &chorus, 1, 8, 3, effect_sounds + 180, 60);
	check_sounds(EQUALIZER, &equalizer, 2, 16, 3, effect_sounds + 240, 60);
	check_sounds(EQUALIZER, &equalizer, 1, 8, 3, effect_sounds + 300, 60);
	check_sounds(GARGLE, &gargle, 2, 16, 3, effect_sounds + 360, 60);
	check_sounds(DISTORTION, NULL, 2, 16, 3, effect_sounds + 420, 7);
	check_sounds(COMPRESSOR, NULL, 2, 16, 60, effect_sounds + 427, 20);
	check_sounds(WAVES, NULL, 2, 16, 8, effect_sounds + 447, 60);
}

#ifndef SHOW_LINES
static void check(BOOL good, const char *what, HRESULT status)
{
	char text[128];
	if (!good)
		say(text, wsprintfA(text, "FAIL %s %08lx\n", what, status));
}

/* The room of I3DL2 starts as the specification says, takes its presets and sounds on after the sound has ended. */
static void check_room(void)
{
	static float sounds[8000];
	WAVEFORMATEX format;
	const DMO_MEDIA_TYPE type = type_of(&format, WAVE_FORMAT_IEEE_FLOAT, 1, 48000, 32);
	IDirectSoundFXI3DL2Reverb *room = NULL;
	IMediaObject *object = NULL;
	IMediaObjectInPlace *in_place = NULL;
	DSFXI3DL2Reverb about = {0};
	HRESULT status = CoCreateInstance(&GUID_DSFX_STANDARD_I3DL2REVERB, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectSoundFXI3DL2Reverb, (void **)&room);
	check(status == S_OK, "room", status);
	if (status != S_OK)
		return;
	status = IDirectSoundFXI3DL2Reverb_GetAllParameters(room, &about);
	check(status == S_OK && about.lRoom == -1000 && about.lReflections == -2602 && about.flHFReference == 5000, "room's parameters", status);
	about.lRoom = 1;
	status = IDirectSoundFXI3DL2Reverb_SetAllParameters(room, &about);
	check(status == E_INVALIDARG, "too loud a room", status);
	status = IDirectSoundFXI3DL2Reverb_SetPreset(room, DSFX_I3DL2_ENVIRONMENT_PRESET_CAVE);
	check(status == S_OK, "preset", status);
	status = IDirectSoundFXI3DL2Reverb_GetAllParameters(room, &about);
	check(status == S_OK && about.lReflections == -602 && about.lRoomHF == 0, "cave", status);
	IDirectSoundFXI3DL2Reverb_QueryInterface(room, &IID_IMediaObject, (void **)&object);
	IDirectSoundFXI3DL2Reverb_QueryInterface(room, &IID_IMediaObjectInPlace, (void **)&in_place);
	IMediaObject_SetInputType(object, 0, &type, 0);
	IMediaObject_SetOutputType(object, 0, &type, 0);
	sounds[0] = 16384;
	status = IMediaObjectInPlace_Process(in_place, sizeof sounds, (BYTE *)sounds, 0, 0);
	int heard = 0;
	for (int each = 1; each < ARRAYSIZE(sounds); ++each)
		heard += sounds[each] > 1 || sounds[each] < -1;
	check(status == S_OK && sounds[0] == 16384 && sounds[500] == 0 && heard > 5, "the room's sound", heard);
	IMediaObjectInPlace_Release(in_place);
	IMediaObject_Release(object);
	IDirectSoundFXI3DL2Reverb_Release(room);
}

static void check_buffer(void)
{
	IDirectSound8 *sound;
	IDirectSoundBuffer *plain;
	IDirectSoundBuffer8 *buffer;
	IDirectSoundFXEcho *echo = NULL;
	WAVEFORMATEX format;
	DWORD results[2] = {99, 99}, playing;
	type_of(&format, WAVE_FORMAT_PCM, 2, RATE, 16);
	const DSBUFFERDESC about = {sizeof about, DSBCAPS_CTRLFX | DSBCAPS_GLOBALFOCUS, RATE, 0, &format, {0}};
	HRESULT status = DirectSoundCreate8(NULL, &sound, NULL);
	check(status == DS_OK, "sound", status);
	if (FAILED(status))
		return;
	IDirectSound8_SetCooperativeLevel(sound, GetDesktopWindow(), DSSCL_PRIORITY);
	status = IDirectSound8_CreateSoundBuffer(sound, &about, &plain, NULL);
	check(status == DS_OK, "buffer", status);
	if (FAILED(status))
		return;
	IDirectSoundBuffer_QueryInterface(plain, &IID_IDirectSoundBuffer8, (void **)&buffer);
	DSEFFECTDESC asked[2] = {{sizeof asked[0], 0, GUID_DSFX_STANDARD_ECHO, 0, 0}, {sizeof asked[0], 0, GUID_DSFX_STANDARD_GARGLE, 0, 0}};
	status = IDirectSoundBuffer8_SetFX(buffer, 2, asked, results);
	check(status == DS_OK && results[0] == DSFXR_LOCSOFTWARE && results[1] == DSFXR_LOCSOFTWARE, "effects", status);
	status = IDirectSoundBuffer8_GetObjectInPath(buffer, &GUID_DSFX_STANDARD_ECHO, 0, &IID_IDirectSoundFXEcho, (void **)&echo);
	check(status == DS_OK && echo, "echo in the path", status);
	if (echo) {
		const DSFXEcho settings = {50, 20, 100, 100, 0};
		status = IDirectSoundFXEcho_SetAllParameters(echo, &settings);
		check(status == DS_OK, "echo's parameters", status);
		IDirectSoundFXEcho_Release(echo);
	}
	status = IDirectSoundBuffer8_GetObjectInPath(buffer, &GUID_All_Objects, 2, &IID_IMediaObject, (void **)&echo);
	check(status == DSERR_OBJECTNOTFOUND, "a third effect", status);
	status = IDirectSoundBuffer8_Play(buffer, 0, 0, DSBPLAY_LOOPING);
	check(status == DS_OK, "playing", status);
	status = IDirectSoundBuffer8_SetFX(buffer, 0, NULL, NULL);
	check(status == DSERR_INVALIDCALL, "effects while playing", status);
	Sleep(200);
	IDirectSoundBuffer8_GetStatus(buffer, &playing);
	check(playing == (DSBSTATUS_PLAYING | DSBSTATUS_LOOPING), "still playing", playing);
	IDirectSoundBuffer8_Stop(buffer);
	status = IDirectSoundBuffer8_SetFX(buffer, 0, NULL, NULL);
	check(status == DS_OK, "no effects", status);
	asked[1].guidDSFXClass = IID_IUnknown;
	status = IDirectSoundBuffer8_SetFX(buffer, 2, asked, results);
	check(FAILED(status) && results[1] != DSFXR_LOCSOFTWARE, "an effect that is not there", status);
	IDirectSoundBuffer8_Release(buffer);
	IDirectSoundBuffer_Release(plain);
	IDirectSound8_Release(sound);
}
#endif

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	CoInitialize(NULL);
	for (int kind = 0; kind < ARRAYSIZE(effects); ++kind) {
		IMediaObject *object = NULL;
		note("%s", effects[kind].name);
		note(" %08lx", CoCreateInstance(effects[kind].id, NULL, CLSCTX_INPROC_SERVER, &IID_IMediaObject, (void **)&object));
		note("\n");
		show_types(object);
		show_parameters(object);
		IMediaObject_Release(object);
		show_settings(kind);
	}
	show_sounds();
#ifndef SHOW_LINES
	check_room();
	check_buffer();
#endif
	measured_end();
}
