/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The media object that reads MPEG layer 3, mp3dmod.dll: the types it takes and makes, and sounds it is given in pieces. */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <cguid.h>
#include <mmreg.h>
#include <mediaobj.h>
#include <dmort.h>
#include <uuids.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "layer3_object_answers.inc"
#endif

#ifndef LAYER3_SOUNDS
#define LAYER3_SOUNDS "testdata/native_loader/layer3_sounds.bin"
#endif
/* Each sound after its size: 44100 and 48000 in two channels, 22050 and 11025 in one. */
__asm__(".section .rdata\n.globl layer3_sounds\nlayer3_sounds:\n.incbin \"" LAYER3_SOUNDS "\"\n.text");
extern const BYTE sounds[] __asm__("layer3_sounds");

DEFINE_GUID(layer3_object, 0xbbeea841, 0x0a63, 0x4f52, 0xa7, 0xab, 0xa9, 0xb3, 0xa8, 0x4e, 0xd3, 0x8a);

/* ---- a buffer of the program ---- */

typedef struct {
	IMediaBuffer face;
	LONG held;
	DWORD length, most;
	BYTE bytes[32768];
} memory;
static HRESULT WINAPI memory_query(IMediaBuffer *self, REFIID iid, void **out)
{
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IMediaBuffer) ? self : NULL;
	return *out ? InterlockedIncrement(&((memory *)self)->held), S_OK : E_NOINTERFACE;
}
static ULONG WINAPI memory_reference(IMediaBuffer *self) { return InterlockedIncrement(&((memory *)self)->held); }
static ULONG WINAPI memory_release(IMediaBuffer *self) { return InterlockedDecrement(&((memory *)self)->held); }
static HRESULT WINAPI memory_set_length(IMediaBuffer *self, DWORD length) { return ((memory *)self)->length = length, S_OK; }
static HRESULT WINAPI memory_most(IMediaBuffer *self, DWORD *out) { return *out = ((memory *)self)->most, S_OK; }
static HRESULT WINAPI memory_get(IMediaBuffer *self, BYTE **bytes, DWORD *length)
{
	if (bytes)
		*bytes = ((memory *)self)->bytes;
	if (length)
		*length = ((memory *)self)->length;
	return S_OK;
}
static const IMediaBufferVtbl memory_table = {memory_query, memory_reference, memory_release, memory_set_length, memory_most, memory_get};
static memory given = {{(void *)&memory_table}, 1}, taken = {{(void *)&memory_table}, 1};

static const char *name_of(const GUID *id)
{
	static const struct { const GUID *id; const char *name; } known[] = {{&MEDIATYPE_Audio, "audio"}, {&MEDIASUBTYPE_PCM, "pcm"}, {&MEDIASUBTYPE_IEEE_FLOAT, "float"}, {&FORMAT_WaveFormatEx, "wave"},
		{&FORMAT_None, "none"}, {&GUID_NULL, "null"}, {&MEDIASUBTYPE_MPEG1AudioPayload, "payload"}};
	for (int at = 0; at < (int)ARRAYSIZE(known); ++at)
		if (IsEqualGUID(known[at].id, id))
			return known[at].name;
	return id->Data1 == WAVE_FORMAT_MPEGLAYER3 ? "mp3" : "other";
}
static void show_type(const DMO_MEDIA_TYPE *type)
{
	const WAVEFORMATEX *const wave = (const WAVEFORMATEX *)type->pbFormat;
	note(" %s", name_of(&type->majortype));
	note(" %s", name_of(&type->subtype));
	note(" fixed %d %d size %d", type->bFixedSizeSamples, type->bTemporalCompression, (int)type->lSampleSize);
	note(" %s %d", name_of(&type->formattype), (int)type->cbFormat);
	if (wave && type->cbFormat >= sizeof *wave)
		note(" [%x %d %d %d %d %d %d]", wave->wFormatTag, wave->nChannels, (int)wave->nSamplesPerSec, (int)wave->nAvgBytesPerSec, wave->nBlockAlign, wave->wBitsPerSample, wave->cbSize);
}

static MPEGLAYER3WAVEFORMAT in_wave;
static WAVEFORMATEX out_wave;
static DMO_MEDIA_TYPE in_type(DWORD rate, WORD channels, DWORD bitrate)
{
	in_wave = (MPEGLAYER3WAVEFORMAT){{WAVE_FORMAT_MPEGLAYER3, channels, rate, bitrate / 8, 1, 0, MPEGLAYER3_WFX_EXTRA_BYTES}, MPEGLAYER3_ID_MPEG, MPEGLAYER3_FLAG_PADDING_OFF, (WORD)((rate < 32000 ? 72 : 144) * bitrate / rate), 1, 0};
	DMO_MEDIA_TYPE out = {.majortype = MEDIATYPE_Audio, .subtype = MEDIASUBTYPE_PCM, .formattype = FORMAT_WaveFormatEx, .cbFormat = sizeof in_wave, .pbFormat = (BYTE *)&in_wave};
	out.subtype.Data1 = WAVE_FORMAT_MPEGLAYER3;
	return out;
}
static DMO_MEDIA_TYPE out_type(DWORD rate, WORD channels, WORD bits, WORD tag)
{
	out_wave = (WAVEFORMATEX){tag, channels, rate, rate * channels * bits / 8, (WORD)(channels * bits / 8), bits, 0};
	DMO_MEDIA_TYPE out = {.majortype = MEDIATYPE_Audio, .subtype = MEDIASUBTYPE_PCM, .bFixedSizeSamples = TRUE, .lSampleSize = out_wave.nBlockAlign, .formattype = FORMAT_WaveFormatEx, .cbFormat = sizeof out_wave, .pbFormat = (BYTE *)&out_wave};
	out.subtype.Data1 = tag;
	return out;
}

static void types(IMediaObject *object)
{
	DWORD ins = 9, outs = 9, flags = 9;
	note("streams %x", (int)IMediaObject_GetStreamCount(object, &ins, &outs));
	note(" %d %d", (int)ins, (int)outs);
	note(" in %x", (int)IMediaObject_GetInputStreamInfo(object, 0, &flags));
	note(" %x", (int)flags);
	note(" out %x", (int)IMediaObject_GetOutputStreamInfo(object, 0, &flags));
	note(" %x", (int)flags);
	note(" second %x %x\n", (int)IMediaObject_GetInputStreamInfo(object, 1, &flags), (int)IMediaObject_GetOutputStreamInfo(object, 1, &flags));
	for (DWORD index = 0; index < 3; ++index) {
		DMO_MEDIA_TYPE type = {{0}};
		const HRESULT status = IMediaObject_GetInputType(object, 0, index, &type);
		note("takes %d %x", (int)index, (int)status);
		if (status == S_OK) {
			show_type(&type);
			MoFreeMediaType(&type);
		}
		note("\n");
	}
	DMO_MEDIA_TYPE type = {{0}};
	note("early out %x", (int)IMediaObject_GetOutputType(object, 0, 0, &type));
	note(" current %x %x", (int)IMediaObject_GetInputCurrentType(object, 0, &type), (int)IMediaObject_GetOutputCurrentType(object, 0, &type));
	DWORD size = 7, look = 7, alignment = 7;
	note(" size %x", (int)IMediaObject_GetInputSizeInfo(object, 0, &size, &look, &alignment));
	note(" %x", (int)IMediaObject_GetOutputSizeInfo(object, 0, &size, &alignment));
	type = out_type(44100, 2, 16, WAVE_FORMAT_PCM);
	note(" set out %x", (int)IMediaObject_SetOutputType(object, 0, &type, 0));
	note(" null %x\n", (int)IMediaObject_SetInputType(object, 0, NULL, 0));
	static const struct { DWORD rate, bitrate; WORD channels; } tried[] = {{44100, 128000, 2}, {48000, 192000, 2}, {22050, 40000, 1}, {8000, 8000, 1}, {12345, 64000, 1}, {44100, 128000, 3}, {96000, 64000, 2}};
	for (int at = 0; at < (int)ARRAYSIZE(tried); ++at) {
		type = in_type(tried[at].rate, tried[at].channels, tried[at].bitrate);
		note("try %d %x", at, (int)IMediaObject_SetInputType(object, 0, &type, DMO_SET_TYPEF_TEST_ONLY));
		type.cbFormat = sizeof(WAVEFORMATEX);
		note(" short %x", (int)IMediaObject_SetInputType(object, 0, &type, DMO_SET_TYPEF_TEST_ONLY));
		type.cbFormat = sizeof in_wave;
		type.formattype = FORMAT_None;
		note(" none %x\n", (int)IMediaObject_SetInputType(object, 0, &type, DMO_SET_TYPEF_TEST_ONLY));
	}
	for (int change = 0; change < 7; ++change) {
		type = in_type(44100, 2, 128000);
		switch (change) {
		case 0: in_wave.wID = 0; break;
		case 1: in_wave.nBlockSize = 0; break;
		case 2: in_wave.wfx.nAvgBytesPerSec = 0; break;
		case 3: in_wave.wfx.nBlockAlign = 0; break;
		case 4: in_wave.wfx.cbSize = 0; break;
		case 5: in_wave.wfx.wFormatTag = WAVE_FORMAT_PCM; break;
		default: type.subtype = MEDIASUBTYPE_PCM; break;
		}
		note(" change %d %x", change, (int)IMediaObject_SetInputType(object, 0, &type, DMO_SET_TYPEF_TEST_ONLY));
	}
	note("\n");
	for (int kind = 0; kind < 3; ++kind) {
		type = kind == 0 ? in_type(44100, 2, 128000) : kind == 1 ? in_type(22050, 1, 40000) : in_type(48000, 2, 192000);
		note("set %x", (int)IMediaObject_SetInputType(object, 0, &type, 0));
		for (DWORD index = 0; index < 20; ++index) {
			DMO_MEDIA_TYPE made = {{0}};
			const HRESULT status = IMediaObject_GetOutputType(object, 0, index, &made);
			note(" makes %d %x", (int)index, (int)status);
			if (status != S_OK)
				break;
			show_type(&made);
			MoFreeMediaType(&made);
		}
		note("\n");
		static const struct { DWORD rate; WORD channels, bits, tag; } wanted[] = {{44100, 2, 16, 1}, {44100, 1, 16, 1}, {44100, 2, 8, 1}, {44100, 2, 24, 1}, {44100, 2, 32, 3}, {22050, 2, 16, 1}, {22050, 1, 16, 1}, {11025, 1, 8, 1}, {48000, 2, 16, 1}, {24000, 1, 16, 1}};
		note("wants");
		for (int at = 0; at < (int)ARRAYSIZE(wanted); ++at) {
			type = out_type(wanted[at].rate, wanted[at].channels, wanted[at].bits, wanted[at].tag);
			note(" %x", (int)IMediaObject_SetOutputType(object, 0, &type, DMO_SET_TYPEF_TEST_ONLY));
		}
		note("\n");
	}
	type = in_type(44100, 2, 128000);
	IMediaObject_SetInputType(object, 0, &type, 0);
	type = out_type(44100, 2, 16, WAVE_FORMAT_PCM);
	note("out %x", (int)IMediaObject_SetOutputType(object, 0, &type, 0));
	type = (DMO_MEDIA_TYPE){{0}};
	note(" current %x", (int)IMediaObject_GetInputCurrentType(object, 0, &type));
	show_type(&type);
	MoFreeMediaType(&type);
	note(" and %x", (int)IMediaObject_GetOutputCurrentType(object, 0, &type));
	show_type(&type);
	MoFreeMediaType(&type);
	note(" size %x", (int)IMediaObject_GetInputSizeInfo(object, 0, &size, &look, &alignment));
	note(" %d %d %d", (int)size, (int)look, (int)alignment);
	note(" %x", (int)IMediaObject_GetOutputSizeInfo(object, 0, &size, &alignment));
	note(" %d %d", (int)size, (int)alignment);
	REFERENCE_TIME late = 5;
	note(" late %x", (int)IMediaObject_GetInputMaxLatency(object, 0, &late));
	note(" %d %x", (int)late, (int)IMediaObject_SetInputMaxLatency(object, 0, 0));
	note(" resources %x", (int)IMediaObject_AllocateStreamingResources(object));
	note(" lock %x %x", (int)IMediaObject_Lock(object, TRUE), (int)IMediaObject_Lock(object, FALSE));
	note(" clear %x", (int)IMediaObject_SetInputType(object, 0, NULL, DMO_SET_TYPEF_CLEAR));
	note(" after %x %x\n", (int)IMediaObject_GetInputCurrentType(object, 0, &type), (int)IMediaObject_GetOutputCurrentType(object, 0, &type));
}

static int loudness(const SHORT *at, int count)
{
	ULONGLONG all = 0;
	for (int index = 0; index < count; ++index)
		all += (LONGLONG)at[index] * at[index];
	int half = 0;
	for (all /= max(count, 1); all > 1; all >>= 1)
		++half;
	return half;
}

static void take_out(IMediaObject *object, DWORD room)
{
	for (int turn = 0; turn < 12; ++turn) {
		DMO_OUTPUT_DATA_BUFFER out = {.pBuffer = &taken.face, .rtTimestamp = -1, .rtTimelength = -1};
		DWORD status = 77;
		taken.length = 0;
		taken.most = room;
		const HRESULT result = IMediaObject_ProcessOutput(object, 0, 1, &out, &status);
		note(" (%x %x", (int)result, (int)out.dwStatus);
		note(" %d at %d long %d loud %d)", (int)taken.length, (int)out.rtTimestamp, (int)out.rtTimelength, loudness((const SHORT *)taken.bytes, taken.length / 2));
		if (result != S_OK || !(out.dwStatus & DMO_OUTPUT_DATA_BUFFERF_INCOMPLETE))
			break;
	}
}

static void sound(IMediaObject *object, int number, const BYTE *from, DWORD size, DWORD rate, WORD channels, DWORD bitrate, DWORD step, DWORD room)
{
	DMO_MEDIA_TYPE type = in_type(rate, channels, bitrate);
	note("sound %d by %d in %d: %x", number, (int)step, (int)room, (int)IMediaObject_SetInputType(object, 0, &type, 0));
	type = out_type(rate, channels, 16, WAVE_FORMAT_PCM);
	note(" %x\n", (int)IMediaObject_SetOutputType(object, 0, &type, 0));
	for (DWORD at = 0; at < size; at += step) {
		DWORD flags = 9;
		given.length = given.most = min(step, size - at);
		memcpy(given.bytes, from + at, given.length);
		note(" ready %x", (int)IMediaObject_GetInputStatus(object, 0, &flags));
		note(" %x", (int)flags);
		note(" put %x", (int)IMediaObject_ProcessInput(object, 0, &given.face, at ? 0 : DMO_INPUT_DATA_BUFFERF_SYNCPOINT | DMO_INPUT_DATA_BUFFERF_TIME, 5000000, 0));
		note(" held %d again %x", (int)given.held, (int)IMediaObject_ProcessInput(object, 0, &given.face, 0, 0, 0));
		take_out(object, room);
		note(" held %d\n", (int)given.held);
	}
	note(" gap %x", (int)IMediaObject_Discontinuity(object, 0));
	take_out(object, room);
	note(" flush %x", (int)IMediaObject_Flush(object));
	take_out(object, room);
	note(" held %d %d\n", (int)given.held, (int)taken.held);
}

int raven_entry(void)
{
	IMediaObject *object = NULL;
	IUnknown *other = NULL;
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	CoInitialize(NULL);
	/* From a library beside this program when there is one, and else the class that is registered. */
	HRESULT (WINAPI *const give)(REFCLSID, REFIID, void **) = GetFileAttributesW(L"mp3dmod.dll") == INVALID_FILE_ATTRIBUTES ? NULL : (void *)GetProcAddress(LoadLibraryW(L".\\mp3dmod.dll"), "DllGetClassObject");
	IClassFactory *factory;
	if (give && SUCCEEDED(give(&layer3_object, &IID_IClassFactory, (void **)&factory)))
		note("object %x", (int)IClassFactory_CreateInstance(factory, NULL, &IID_IMediaObject, (void **)&object));
	else
		note("object %x", (int)CoCreateInstance(&layer3_object, NULL, CLSCTX_INPROC_SERVER, &IID_IMediaObject, (void **)&object));
	if (!object) {
		note("\n");
		measured_end();
	}
	static const struct { const char *name; const GUID *iid; } faces[] = {{"streaming", &IID_IPersistStream}, {"properties", &IID_IPropertyBag}, {"in place", &IID_IMediaObjectInPlace}, {"quality", &IID_IDMOQualityControl}};
	for (int at = 0; at < (int)ARRAYSIZE(faces); ++at) {
		note(" %s %x", faces[at].name, (int)IMediaObject_QueryInterface(object, faces[at].iid, (void **)&other));
		if (other)
			IUnknown_Release(other);
		other = NULL;
	}
	note("\n");
	types(object);
	const BYTE *at = sounds, *parts[4];
	DWORD sizes[4];
	for (int number = 0; number < 4; ++number) {
		memcpy(&sizes[number], at, 4);
		parts[number] = at + 4;
		at += 4 + sizes[number];
	}
	sound(object, 0, parts[0], sizes[0], 44100, 2, 128000, sizes[0], 32768);
	sound(object, 0, parts[0], sizes[0], 44100, 2, 128000, 1000, 16384);
	sound(object, 0, parts[0], sizes[0], 44100, 2, 128000, 1000, 4608);
	sound(object, 0, parts[0], sizes[0], 44100, 2, 128000, 1000, 1000);
	sound(object, 1, parts[1], sizes[1], 22050, 1, 40000, 700, 16384);
	sound(object, 2, parts[2], sizes[2], 48000, 2, 192000, sizes[2], 32768);
	note("left %d\n", (int)IMediaObject_Release(object));
	CoUninitialize();
	measured_end();
	return 0;
}
