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
