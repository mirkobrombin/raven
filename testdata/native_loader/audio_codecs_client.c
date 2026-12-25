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
