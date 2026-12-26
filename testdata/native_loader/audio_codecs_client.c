/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The audio compression manager and the codecs every Windows has: the drivers there are, the formats each knows, what they make of the same sounds, and a
 * driver that a program brings along. */
#include <windows.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <msacm.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "audio_codecs_answers.inc"
#endif

typedef union {
	WAVEFORMATEX plain;
	BYTE bytes[512];
} format;

static UINT seed;
static int chance(void)
{
	seed = seed * 1103515245u + 12345u;
	return (int)(seed >> 16 & 0x7fff);
}

static UINT sum_of(const void *bytes, DWORD size)
{
	UINT sum = 2166136261u;
	for (DWORD index = 0; index < size; ++index)
		sum = (sum ^ ((const BYTE *)bytes)[index]) * 16777619u;
	return sum;
}

static void note_format(const WAVEFORMATEX *is)
{
	note("%x/%d/%d/%d/%d/%d", is->wFormatTag, is->nChannels, is->nSamplesPerSec, is->nAvgBytesPerSec, is->nBlockAlign, is->wBitsPerSample);
	if (is->wFormatTag != WAVE_FORMAT_PCM) {
		note("+%d", is->cbSize);
		for (int index = 0; index < is->cbSize && index < 40; ++index)
			note("%s%02x", index ? "" : ":", ((const BYTE *)(is + 1))[index]);
	}
}

static void pcm(format *out, int channels, int rate, int bits)
{
	memset(out, 0, sizeof *out);
	out->plain.wFormatTag = WAVE_FORMAT_PCM, out->plain.nChannels = (WORD)channels, out->plain.nSamplesPerSec = rate, out->plain.wBitsPerSample = (WORD)bits;
	out->plain.nBlockAlign = (WORD)(channels * bits / 8), out->plain.nAvgBytesPerSec = rate * out->plain.nBlockAlign;
}

/* ---- what there is ---- */

static BOOL usual(const WCHAR *name)
{
	static const WCHAR *const names[] = {L"Microsoft IMA ADPCM", L"MS-ADPCM", L"Microsoft CCITT G.711", L"Microsoft GSM 6.10", L"MS-PCM"};
	for (int index = 0; index < (int)ARRAYSIZE(names); ++index)
		if (!lstrcmpiW(name, names[index]))
			return TRUE;
	return FALSE;
}

static HACMDRIVERID ids[20];
static int count;
static BOOL CALLBACK on_driver(HACMDRIVERID id, DWORD_PTR instance, DWORD support)
{
	ACMDRIVERDETAILSW about;
	(void)instance;
	memset(&about, 0, sizeof about);
	about.cbStruct = sizeof about;
	const MMRESULT result = acmDriverDetailsW(id, &about, 0);
	if (!usual(about.szShortName))
		return TRUE;
	note("driver [%S] [%S] %d support %x of %x type %x %x maker %d %d version %x acm %x tags %d filters %d icon %d\n", about.szShortName, about.szLongName, result, support, about.fdwSupport, about.fccType, about.fccComp,
		about.wMid, about.wPid, about.vdwDriver, about.vdwACM, about.cFormatTags, about.cFilterTags, about.hicon != NULL);
	note("  [%S] [%S] [%S]\n", about.szCopyright, about.szLicensing, about.szFeatures);
	if (count < (int)ARRAYSIZE(ids))
		ids[count++] = id;
	return TRUE;
}

static BOOL CALLBACK on_tag(HACMDRIVERID id, LPACMFORMATTAGDETAILSW about, DWORD_PTR instance, DWORD support)
{
	(void)id, (void)instance;
	note("  tag %d %x size %d support %x of %x formats %d [%S]\n", about->dwFormatTagIndex, about->dwFormatTag, about->cbFormatSize, support, about->fdwSupport, about->cStandardFormats, about->szFormatTag);
	return TRUE;
}

static int each;
static BOOL CALLBACK on_format(HACMDRIVERID id, LPACMFORMATDETAILSW about, DWORD_PTR instance, DWORD support)
{
	(void)id, (void)instance;
	note("  format %d support %x ", about->dwFormatIndex, support);
	note_format(about->pwfx);
	note(" [%S]\n", about->szFormat);
	++each;
	return TRUE;
}

static void what_there_is(void)
{
	static const struct { const char *name; UINT metric; } metrics[] = {{"drivers", ACM_METRIC_COUNT_DRIVERS}, {"codecs", ACM_METRIC_COUNT_CODECS}, {"converters", ACM_METRIC_COUNT_CONVERTERS}, {"filters", ACM_METRIC_COUNT_FILTERS},
		{"disabled", ACM_METRIC_COUNT_DISABLED}, {"hardware", ACM_METRIC_COUNT_HARDWARE}, {"local", ACM_METRIC_COUNT_LOCAL_DRIVERS}, {"format", ACM_METRIC_MAX_SIZE_FORMAT}, {"filter", ACM_METRIC_MAX_SIZE_FILTER}, {"nothing", 999}};
	note("version %x\n", acmGetVersion() >> 24);
	for (int index = 0; index < (int)ARRAYSIZE(metrics); ++index) {
		DWORD value = 0xdead;
		const MMRESULT result = acmMetrics(NULL, metrics[index].metric, &value);
		note("%s %d %d\n", metrics[index].name, result, value);
	}
	note("enumerated %d\n", acmDriverEnum(on_driver, 0, 0));
	for (int index = 0; index < count; ++index) {
		HACMDRIVER driver;
		HACMDRIVERID same = NULL;
		static format room;
		ACMFORMATTAGDETAILSW tag = {sizeof tag};
		ACMFORMATDETAILSW about = {sizeof about};
		note("open %d", acmDriverOpen(&driver, ids[index], 0));
		note(" id %d", acmDriverID((HACMOBJ)driver, &same, 0));
		note(" %d", same == ids[index]);
		DWORD value = 0;
		note(" size %d", acmMetrics((HACMOBJ)driver, ACM_METRIC_MAX_SIZE_FORMAT, &value));
		note(" %d", value);
		note(" priority %d", acmMetrics((HACMOBJ)ids[index], ACM_METRIC_DRIVER_PRIORITY, &value));
		note(" support %d", acmMetrics((HACMOBJ)ids[index], ACM_METRIC_DRIVER_SUPPORT, &value));
		note(" %x\n", value);
		note("tags %d\n", acmFormatTagEnumW(driver, &tag, on_tag, 0, 0));
		memset(&room, 0, sizeof room);
		about.pwfx = &room.plain, about.cbwfx = sizeof room, about.dwFormatTag = WAVE_FORMAT_UNKNOWN;
		each = 0;
		note("formats %d", acmFormatEnumW(driver, &about, on_format, 0, 0));
		note(" of %d\n", each);
		note("close %d\n", acmDriverClose(driver, 0));
	}
}

/* ---- sounds ---- */

static BYTE sound[96000], packed[96000], back[200000];

/* A loud tone that slides, with noise over it. */
static void make_sound(const WAVEFORMATEX *is, DWORD frames)
{
	int step = 700, place = 0;
	seed = 5;
	for (DWORD frame = 0; frame < frames; ++frame)
		for (int channel = 0; channel < is->nChannels; ++channel) {
			place = (place + step + channel * 13) & 0xffff;
			step += !(frame & 63);
			int value = (place < 0x8000 ? place : 0xffff - place) * 2 - 0x8000;
			value = value * (int)(frame % 2000) / 2200 + (chance() - 0x4000) / 32;
			const DWORD at = frame * is->nChannels + channel;
			if (is->wBitsPerSample == 16)
				((SHORT *)sound)[at] = (SHORT)value;
			else
				sound[at] = (BYTE)((value >> 8) + 128);
		}
}

static DWORD turn(const char *what, const WAVEFORMATEX *from, const WAVEFORMATEX *to, const BYTE *in, DWORD size, BYTE *out, DWORD room, DWORD how)
{
	HACMSTREAM stream = NULL;
	ACMSTREAMHEADER header;
	DWORD wide = 0, needed = 0;
	const MMRESULT opened = acmStreamOpen(&stream, NULL, (WAVEFORMATEX *)from, (WAVEFORMATEX *)to, NULL, 0, 0, how);
	note("%s: open %d", what, opened);
	if (opened) {
		note("\n");
		return 0;
	}
	note(" sizes %d", acmStreamSize(stream, size, &wide, ACM_STREAMSIZEF_SOURCE));
	note(" %d", wide);
	note(" %d", acmStreamSize(stream, 10000, &needed, ACM_STREAMSIZEF_DESTINATION));
	note(" %d", needed);
	memset(&header, 0, sizeof header);
	header.cbStruct = sizeof header, header.pbSrc = (BYTE *)in, header.cbSrcLength = size, header.pbDst = out, header.cbDstLength = min(wide ? wide : room, room);
	memset(out, 0, room);
	note(" prepare %d", acmStreamPrepareHeader(stream, &header, 0));
	note(" %x", header.fdwStatus);
	note(" convert %d", acmStreamConvert(stream, &header, ACM_STREAMCONVERTF_BLOCKALIGN | ACM_STREAMCONVERTF_START));
	note(" used %d made %d %x sum %x", header.cbSrcLengthUsed, header.cbDstLengthUsed, header.fdwStatus, sum_of(out, header.cbDstLengthUsed));
	header.cbSrcLength = size;
	note(" away %d", acmStreamUnprepareHeader(stream, &header, 0));
	note(" close %d\n", acmStreamClose(stream, 0));
	return header.cbDstLengthUsed;
}

/* PCM to a format and back again, with all the standard formats a codec has. */
static int tag_wanted;
static BOOL CALLBACK there_and_back(HACMDRIVERID id, LPACMFORMATDETAILSW about, DWORD_PTR instance, DWORD support)
{
	(void)id, (void)instance, (void)support;
	format plain;
	if ((int)about->pwfx->wFormatTag != tag_wanted)
		return TRUE;
	for (int bits = 16; bits >= 8; bits -= 8) {
		pcm(&plain, about->pwfx->nChannels, about->pwfx->nSamplesPerSec, bits);
		make_sound(&plain.plain, 6000);
		note("%S %d bits\n", about->szFormat, bits);
		const DWORD size = turn(" there", &plain.plain, about->pwfx, sound, 6000 * plain.plain.nBlockAlign, packed, sizeof packed, ACM_STREAMOPENF_NONREALTIME);
		turn(" back", about->pwfx, &plain.plain, packed, size, back, sizeof back, 0);
	}
	return TRUE;
}

static void sounds(void)
{
	static const int tags[] = {WAVE_FORMAT_ADPCM, WAVE_FORMAT_IMA_ADPCM, WAVE_FORMAT_ALAW, WAVE_FORMAT_MULAW, WAVE_FORMAT_GSM610};
	for (int index = 0; index < (int)ARRAYSIZE(tags); ++index) {
		static format room;
		ACMFORMATDETAILSW about = {sizeof about};
		memset(&room, 0, sizeof room);
		room.plain.wFormatTag = (WORD)tags[index];
		about.pwfx = &room.plain, about.cbwfx = sizeof room, about.dwFormatTag = tags[index];
		tag_wanted = tags[index];
		note("tag %x %d\n", tags[index], acmFormatEnumW(NULL, &about, there_and_back, 0, ACM_FORMATENUMF_WFORMATTAG));
	}
	/* Between kinds of PCM. */
	static const struct { short channels, bits; int rate; } kinds[] = {{1, 8, 11025}, {1, 16, 11025}, {2, 16, 22050}, {2, 8, 44100}, {1, 16, 44100}, {2, 16, 48000}, {1, 16, 8000}};
	for (int from = 0; from < (int)ARRAYSIZE(kinds); ++from)
		for (int to = 0; to < (int)ARRAYSIZE(kinds); ++to) {
			format one, other;
			char what[80];
			pcm(&one, kinds[from].channels, kinds[from].rate, kinds[from].bits);
			pcm(&other, kinds[to].channels, kinds[to].rate, kinds[to].bits);
			make_sound(&one.plain, 5000);
			wsprintfA(what, "%d/%d/%d to %d/%d/%d", kinds[from].channels, kinds[from].bits, kinds[from].rate, kinds[to].channels, kinds[to].bits, kinds[to].rate);
			turn(what, &one.plain, &other.plain, sound, 5000 * one.plain.nBlockAlign, back, sizeof back, ACM_STREAMOPENF_NONREALTIME);
		}
}

/* ---- suggestions and descriptions ---- */

static void suggest(const WAVEFORMATEX *from, WAVEFORMATEX *to, DWORD how)
{
	note("suggest %x for ", how);
	note_format(from);
	const MMRESULT result = acmFormatSuggest(NULL, (WAVEFORMATEX *)from, to, sizeof(format), how);
	note(": %d ", result);
	if (!result)
		note_format(to);
	note("\n");
}

static void suggestions(void)
{
	static const struct { short channels, bits; int rate; } kinds[] = {{1, 16, 22050}, {2, 16, 44100}, {1, 8, 8000}, {2, 8, 12345}};
	static const int tags[] = {WAVE_FORMAT_PCM, WAVE_FORMAT_ADPCM, WAVE_FORMAT_IMA_ADPCM, WAVE_FORMAT_ALAW, WAVE_FORMAT_MULAW, WAVE_FORMAT_GSM610, 0x7777};
	for (int kind = 0; kind < (int)ARRAYSIZE(kinds); ++kind)
		for (int tag = 0; tag < (int)ARRAYSIZE(tags); ++tag) {
			format from, to, again;
			pcm(&from, kinds[kind].channels, kinds[kind].rate, kinds[kind].bits);
			memset(&to, 0, sizeof to);
			to.plain.wFormatTag = (WORD)tags[tag];
			suggest(&from.plain, &to.plain, ACM_FORMATSUGGESTF_WFORMATTAG);
			if (tags[tag] != WAVE_FORMAT_PCM && to.plain.nChannels) {
				memset(&again, 0, sizeof again);
				again.plain.wFormatTag = WAVE_FORMAT_PCM;
				suggest(&to.plain, &again.plain, ACM_FORMATSUGGESTF_WFORMATTAG);
				again.plain.wBitsPerSample = 8;
				suggest(&to.plain, &again.plain, ACM_FORMATSUGGESTF_WFORMATTAG | ACM_FORMATSUGGESTF_WBITSPERSAMPLE);
				again.plain.nSamplesPerSec = 11025;
				suggest(&to.plain, &again.plain, ACM_FORMATSUGGESTF_WFORMATTAG | ACM_FORMATSUGGESTF_NSAMPLESPERSEC);
			}
		}
	format from, to;
	pcm(&from, 2, 44100, 16);
	memset(&to, 0, sizeof to);
	suggest(&from.plain, &to.plain, 0);
	to.plain.nChannels = 1, to.plain.nSamplesPerSec = 22050, to.plain.wBitsPerSample = 8;
	suggest(&from.plain, &to.plain, ACM_FORMATSUGGESTF_NCHANNELS | ACM_FORMATSUGGESTF_NSAMPLESPERSEC | ACM_FORMATSUGGESTF_WBITSPERSAMPLE);
	/* The words for a format, and for a tag. */
	static const int about_tags[] = {WAVE_FORMAT_PCM, WAVE_FORMAT_ADPCM, WAVE_FORMAT_IMA_ADPCM, WAVE_FORMAT_ALAW, WAVE_FORMAT_MULAW, WAVE_FORMAT_GSM610, 0x7777};
	for (int tag = 0; tag < (int)ARRAYSIZE(about_tags); ++tag) {
		ACMFORMATTAGDETAILSW about = {sizeof about};
		about.dwFormatTag = about_tags[tag];
		note("tag %x: %d", about_tags[tag], acmFormatTagDetailsW(NULL, &about, ACM_FORMATTAGDETAILSF_FORMATTAG));
		note(" index %d size %d support %x formats %d [%S]", about.dwFormatTagIndex, about.cbFormatSize, about.fdwSupport, about.cStandardFormats, about.szFormatTag);
		about.dwFormatTag = about_tags[tag], about.fdwSupport = 0;
		note(" largest %d %d\n", acmFormatTagDetailsW(NULL, &about, ACM_FORMATTAGDETAILSF_LARGESTSIZE), about.cbFormatSize);
	}
	for (int kind = 0; kind < 3; ++kind) {
		ACMFORMATDETAILSW about = {sizeof about};
		pcm(&from, kinds[kind].channels, kinds[kind].rate, kinds[kind].bits);
		about.pwfx = &from.plain, about.cbwfx = kind == 1 ? sizeof(WAVEFORMATEX) : sizeof(PCMWAVEFORMAT), about.dwFormatTag = WAVE_FORMAT_PCM;
		note("details %d", acmFormatDetailsW(NULL, &about, ACM_FORMATDETAILSF_FORMAT));
		note(" support %x [%S]\n", about.fdwSupport, about.szFormat);
	}
}

/* ---- a driver of the program ---- */

/* The part of the driver interface that is used here, which the headers of the SDK for drivers have. */
enum { DM_BASE = 0x6000, DM_DRIVER_NOTIFY = DM_BASE + 1, DM_DRIVER_DETAILS = DM_BASE + 10, DM_HARDWARE_IN = DM_BASE + 20, DM_TAG_DETAILS = DM_BASE + 25, DM_FORMAT_DETAILS, DM_FORMAT_SUGGEST, DM_FILTERTAG_DETAILS = DM_BASE + 50,
	DM_FILTER_DETAILS, DM_STREAM_OPEN = DM_BASE + 76, DM_STREAM_CLOSE, DM_STREAM_SIZE, DM_STREAM_CONVERT, DM_STREAM_RESET, DM_STREAM_PREPARE, DM_STREAM_UNPREPARE };
#include <pshpack1.h>
typedef struct { DWORD cbStruct; WAVEFORMATEX *pwfxSrc, *pwfxDst; WAVEFILTER *pwfltr; DWORD_PTR dwCallback, dwInstance; DWORD fdwOpen, fdwDriver; DWORD_PTR dwDriver; HACMSTREAM has; } stream_instance;
typedef struct { DWORD cbStruct, fdwSize, cbSrcLength, cbDstLength; } stream_size;
typedef struct { DWORD cbStruct, fdwStatus; DWORD_PTR dwUser; BYTE *pbSrc; DWORD cbSrcLength, cbSrcLengthUsed; DWORD_PTR dwSrcUser; BYTE *pbDst; DWORD cbDstLength, cbDstLengthUsed; } stream_header;
typedef struct { DWORD cbStruct, fdwSuggest; WAVEFORMATEX *pwfxSrc; DWORD cbwfxSrc; WAVEFORMATEX *pwfxDst; DWORD cbwfxDst; } suggestion;
#include <poppack.h>

static LRESULT CALLBACK own_driver(DWORD_PTR id, HDRVR driver, UINT message, LPARAM first, LPARAM second)
{
	(void)driver;
	note("<%x %d>", message, id == 0x1234);
	switch (message) {
	case DRV_LOAD: case DRV_ENABLE: case DRV_DISABLE: case DRV_FREE: case DRV_CLOSE: return 1;
	case DRV_OPEN: return 0x1234;
	case DM_DRIVER_DETAILS: {
		ACMDRIVERDETAILSW *about = (ACMDRIVERDETAILSW *)first;
		about->fccType = ACMDRIVERDETAILS_FCCTYPE_AUDIOCODEC, about->fdwSupport = ACMDRIVERDETAILS_SUPPORTF_CODEC, about->cFormatTags = 2, about->vdwACM = 0x4000000, about->vdwDriver = 0x1020003;
		lstrcpynW(about->szShortName, L"Raven turn", 32);
		lstrcpynW(about->szLongName, L"Raven turned samples", 128);
		return MMSYSERR_NOERROR;
	}
	case DM_TAG_DETAILS: {
		ACMFORMATTAGDETAILSW *about = (ACMFORMATTAGDETAILSW *)first;
		note("(%x)", (UINT)second & 0xf);
		if ((second & 0xf) == ACM_FORMATTAGDETAILSF_INDEX)
			about->dwFormatTag = about->dwFormatTagIndex ? 0x7755 : WAVE_FORMAT_PCM;
		else if ((second & 0xf) == ACM_FORMATTAGDETAILSF_LARGESTSIZE && !about->dwFormatTag)
			about->dwFormatTag = 0x7755;
		if (about->dwFormatTag != 0x7755 && about->dwFormatTag != WAVE_FORMAT_PCM)
			return ACMERR_NOTPOSSIBLE;
		about->dwFormatTagIndex = about->dwFormatTag != WAVE_FORMAT_PCM, about->cbFormatSize = about->dwFormatTag == WAVE_FORMAT_PCM ? 16 : 20, about->fdwSupport = ACMDRIVERDETAILS_SUPPORTF_CODEC, about->cStandardFormats = 1;
		lstrcpynW(about->szFormatTag, about->dwFormatTag == WAVE_FORMAT_PCM ? L"" : L"Turned", 48);
		return MMSYSERR_NOERROR;
	}
	case DM_FORMAT_DETAILS: {
		ACMFORMATDETAILSW *about = (ACMFORMATDETAILSW *)first;
		note("(%x)", (UINT)second & 0xf);
		if ((second & 0xf) == ACM_FORMATDETAILSF_INDEX) {
			if (about->dwFormatIndex)
				return ACMERR_NOTPOSSIBLE;
			about->pwfx->wFormatTag = (WORD)about->dwFormatTag, about->pwfx->nChannels = 1, about->pwfx->nSamplesPerSec = 9000, about->pwfx->nAvgBytesPerSec = 18000, about->pwfx->nBlockAlign = 2, about->pwfx->wBitsPerSample = 16;
			if (about->dwFormatTag != WAVE_FORMAT_PCM)
				about->pwfx->cbSize = 2, *(WORD *)(about->pwfx + 1) = 0x4321;
		}
		about->fdwSupport = ACMDRIVERDETAILS_SUPPORTF_CODEC, about->szFormat[0] = 0;
		return MMSYSERR_NOERROR;
	}
	case DM_FORMAT_SUGGEST: {
		const suggestion *about = (const suggestion *)first;
		memcpy(about->pwfxDst, about->pwfxSrc, sizeof(PCMWAVEFORMAT));
		about->pwfxDst->wFormatTag = about->pwfxSrc->wFormatTag == 0x7755 ? WAVE_FORMAT_PCM : 0x7755;
		return MMSYSERR_NOERROR;
	}
	case DM_STREAM_OPEN: {
		const stream_instance *about = (const stream_instance *)first;
		note("(%d %x)", (int)about->cbStruct == (int)sizeof *about, about->fdwOpen);
		return about->pwfxSrc->wFormatTag == 0x7755 || about->pwfxDst->wFormatTag == 0x7755 ? MMSYSERR_NOERROR : ACMERR_NOTPOSSIBLE;
	}
	case DM_STREAM_CLOSE: return MMSYSERR_NOERROR;
	case DM_STREAM_SIZE: {
		stream_size *about = (stream_size *)second;
		if (about->fdwSize == ACM_STREAMSIZEF_SOURCE)
			about->cbDstLength = about->cbSrcLength;
		else
			about->cbSrcLength = about->cbDstLength;
		return MMSYSERR_NOERROR;
	}
	case DM_STREAM_CONVERT: {
		stream_header *about = (stream_header *)second;
		const DWORD size = min(about->cbSrcLength, about->cbDstLength);
		for (DWORD index = 0; index < size; ++index)
			about->pbDst[index] = about->pbSrc[index] ^ 0x55;
		about->cbSrcLengthUsed = about->cbDstLengthUsed = size;
		return MMSYSERR_NOERROR;
	}
	}
	return MMSYSERR_NOTSUPPORTED;
}

static void own(void)
{
	HACMDRIVERID id = NULL;
	HACMDRIVER driver = NULL;
	ACMDRIVERDETAILSW details = {sizeof details};
	format from, to;
	DWORD value = 0;
	note("add %d", acmDriverAddW(&id, GetModuleHandleW(NULL), (LPARAM)own_driver, 0, ACM_DRIVERADDF_FUNCTION));
	note(" %d\n", id != NULL);
	note("details %d", acmDriverDetailsW(id, &details, 0));
	note(" [%S] support %x\n", details.szShortName, details.fdwSupport);
	note("local %d", acmMetrics(NULL, ACM_METRIC_COUNT_LOCAL_DRIVERS, &value));
	note(" %d\n", value);
	note("open %d", acmDriverOpen(&driver, id, 0));
	note("\nmessage %d", (int)acmDriverMessage(driver, DRV_USER + 5, 1, 2));
	note("\nclose %d\n", acmDriverClose(driver, 0));
	pcm(&from, 1, 9000, 16);
	memset(&to, 0, sizeof to);
	to.plain.wFormatTag = 0x7755;
	note("suggest %d", acmFormatSuggest(NULL, &from.plain, &to.plain, sizeof to, ACM_FORMATSUGGESTF_WFORMATTAG));
	note(" %x %d\n", to.plain.wFormatTag, to.plain.nSamplesPerSec);
	to.plain.cbSize = 2;
	for (int index = 0; index < 64; ++index)
		sound[index] = (BYTE)index;
	turn("own", &from.plain, &to.plain, sound, 64, back, 64, 0);
	turn("own back", &to.plain, &from.plain, back, 64, packed, 64, ACM_STREAMOPENF_QUERY);
	note("off %d\n", acmDriverPriority(id, 0, ACM_DRIVERPRIORITYF_DISABLE));
	turn("own off", &from.plain, &to.plain, sound, 64, back, 64, 0);
	note("on %d\n", acmDriverPriority(id, 1, ACM_DRIVERPRIORITYF_ENABLE));
	note("remove %d\n", acmDriverRemove(id, 0));
	note("again %d\n", acmDriverRemove(id, 0));
	turn("own gone", &from.plain, &to.plain, sound, 64, back, 64, 0);
}

/* ---- what goes wrong ---- */

static void refusals(void)
{
	format from, to;
	HACMSTREAM stream;
	ACMSTREAMHEADER header = {sizeof header};
	DWORD value;
	pcm(&from, 1, 22050, 16);
	pcm(&to, 1, 22050, 8);
	note("open %d", acmStreamOpen(&stream, NULL, &from.plain, NULL, NULL, 0, 0, 0));
	note(" %d", acmStreamOpen(&stream, NULL, &from.plain, &to.plain, NULL, 0, 0, ACM_STREAMOPENF_QUERY));
	note(" %d", acmStreamOpen(&stream, NULL, &from.plain, &to.plain, NULL, 0, 0, 0x8000));
	from.plain.wFormatTag = 0x7777;
	note(" %d", acmStreamOpen(&stream, NULL, &from.plain, &to.plain, NULL, 0, 0, 0));
	pcm(&from, 1, 22050, 16);
	note(" %d\n", acmStreamOpen(&stream, NULL, &from.plain, &to.plain, NULL, 0, 0, 0));
	note("size %d", acmStreamSize(stream, 0, &value, 0));
	note(" %d", acmStreamSize(stream, 1, &value, 0));
	note(" %d", acmStreamSize(stream, 3, &value, 0));
	note(" %d\n", value);
	header.pbSrc = sound, header.cbSrcLength = 100, header.pbDst = back, header.cbDstLength = 20;
	note("convert %d", acmStreamConvert(stream, &header, 0));
	note(" prepare %d", acmStreamPrepareHeader(stream, &header, 0));
	note(" again %d", acmStreamPrepareHeader(stream, &header, 0));
	note(" convert %d", acmStreamConvert(stream, &header, 0));
	note(" %d %d", header.cbSrcLengthUsed, header.cbDstLengthUsed);
	header.cbSrcLength = 7;
	note(" odd %d", acmStreamConvert(stream, &header, ACM_STREAMCONVERTF_BLOCKALIGN));
	note(" %d %d", header.cbSrcLengthUsed, header.cbDstLengthUsed);
	note(" close %d", acmStreamClose(stream, 0));
	header.cbSrcLength = 100;
	note(" away %d", acmStreamUnprepareHeader(stream, &header, 0));
	note(" again %d", acmStreamUnprepareHeader(stream, &header, 0));
	note(" reset %d", acmStreamReset(stream, 0));
	note(" close %d %d\n", acmStreamClose(stream, 0), acmDriverClose(NULL, 0));
}

/* ---- lists over all drivers ---- */

static BOOL CALLBACK each_tag(HACMDRIVERID id, LPACMFORMATTAGDETAILSW about, DWORD_PTR stop, DWORD support)
{
	(void)id;
	note(" %x:%x:%d", about->dwFormatTag, support, about->cStandardFormats);
	return stop != about->dwFormatTag;
}

static int listed;
static BOOL CALLBACK each_format(HACMDRIVERID id, LPACMFORMATDETAILSW about, DWORD_PTR most, DWORD support)
{
	(void)id;
	note(" %x/%d/%d/%d:%x", about->pwfx->wFormatTag, about->pwfx->nChannels, about->pwfx->nSamplesPerSec, about->pwfx->wBitsPerSample, support);
	return ++listed < (int)most;
}

static void list_formats(const char *what, DWORD tag, DWORD how, int channels, int rate, int bits)
{
	static format room;
	ACMFORMATDETAILSW about = {sizeof about};
	memset(&room, 0, sizeof room);
	pcm(&room, channels, rate, bits);
	about.pwfx = &room.plain, about.cbwfx = sizeof room, about.dwFormatTag = tag;
	if (tag)
		room.plain.wFormatTag = (WORD)tag;
	listed = 0;
	note("%s", what);
	const MMRESULT result = acmFormatEnumW(NULL, &about, each_format, 200, how);
	note(" = %d, %d\n", result, listed);
}

static void lists(void)
{
	ACMFORMATTAGDETAILSW tag = {sizeof tag};
	ACMFILTERTAGDETAILSW filter = {sizeof filter};
	note("all tags");
	note(" = %d\n", acmFormatTagEnumW(NULL, &tag, each_tag, 0, 0));
	note("until ADPCM");
	note(" = %d\n", acmFormatTagEnumW(NULL, &tag, each_tag, WAVE_FORMAT_ADPCM, 0));
	list_formats("all", 0, 0, 1, 8000, 16);
	list_formats("PCM", WAVE_FORMAT_PCM, ACM_FORMATENUMF_WFORMATTAG, 1, 8000, 16);
	list_formats("mono", 0, ACM_FORMATENUMF_NCHANNELS, 1, 8000, 16);
	list_formats("22050", 0, ACM_FORMATENUMF_NSAMPLESPERSEC, 1, 22050, 16);
	list_formats("4 bits", 0, ACM_FORMATENUMF_WBITSPERSAMPLE, 1, 22050, 4);
	list_formats("both", 0, ACM_FORMATENUMF_NSAMPLESPERSEC | ACM_FORMATENUMF_NCHANNELS | ACM_FORMATENUMF_WBITSPERSAMPLE, 2, 44100, 16);
	list_formats("converts", 0, ACM_FORMATENUMF_CONVERT, 1, 22050, 16);
	list_formats("converts stereo 8", 0, ACM_FORMATENUMF_CONVERT, 2, 44100, 8);
	list_formats("suggests", 0, ACM_FORMATENUMF_SUGGEST, 1, 22050, 16);
	list_formats("none", 0x7777, ACM_FORMATENUMF_WFORMATTAG, 1, 22050, 16);
	list_formats("hardware", 0, ACM_FORMATENUMF_HARDWARE, 1, 22050, 16);
	list_formats("bad flags", 0, 0x4000, 1, 22050, 16);
	note("filters %d", acmFilterTagEnumW(NULL, &filter, NULL, 0, 0));
	tag.dwFormatTagIndex = 0;
	note(" index alone %d", acmFormatTagDetailsW(NULL, &tag, ACM_FORMATTAGDETAILSF_INDEX));
	tag.cbStruct = 3;
	note(" short %d", acmFormatTagDetailsW(NULL, &tag, ACM_FORMATTAGDETAILSF_FORMATTAG));
	tag.cbStruct = sizeof tag;
	note(" flags %d\n", acmFormatTagDetailsW(NULL, &tag, 0x100));
	format room;
	ACMFORMATDETAILSA narrow = {sizeof narrow};
	ACMFORMATTAGDETAILSA narrow_tag = {sizeof narrow_tag};
	pcm(&room, 1, 11025, 8);
	narrow.pwfx = &room.plain, narrow.cbwfx = sizeof room, narrow.dwFormatTag = WAVE_FORMAT_PCM;
	note("narrow %d", acmFormatDetailsA(NULL, &narrow, ACM_FORMATDETAILSF_FORMAT));
	note(" [%s]", narrow.szFormat);
	narrow_tag.dwFormatTag = WAVE_FORMAT_GSM610;
	note(" %d", acmFormatTagDetailsA(NULL, &narrow_tag, ACM_FORMATTAGDETAILSF_FORMATTAG));
	note(" [%s]\n", narrow_tag.szFormatTag);
}

int raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	what_there_is();
	suggestions();
	sounds();
	own();
	refusals();
	lists();
	measured_end();
	return 0;
}
