/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The audio compression manager's driver for MPEG layer 3: what it says of itself, and four short sounds that it reads. */
#include <windows.h>
#include <mmreg.h>
#include <msacm.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "layer3_codec_answers.inc"
#endif

/* Each sound after its size: 44100 and 48000 in two channels, 22050 and 11025 in one. */
__asm__(".section .rdata\n.globl layer3_sounds\nlayer3_sounds:\n.incbin \"" LAYER3_SOUNDS "\"\n.text");
extern const BYTE sounds[] __asm__("layer3_sounds");

static BYTE plain[1 << 19];
static HACMDRIVERID driver;

static BOOL CALLBACK seen_driver(HACMDRIVERID id, DWORD_PTR context, DWORD support)
{
	ACMDRIVERDETAILSA about = {.cbStruct = sizeof about};
	if (!acmDriverDetailsA(id, &about, 0) && about.wPid == 9 && about.wMid == 172) {
		driver = id;
		note("driver %s| long %s| support %x versions %x %x tags %d filters %d\n", about.szShortName, about.szLongName, (int)support, (int)about.vdwACM, (int)about.vdwDriver, (int)about.cFormatTags, (int)about.cFilterTags);
		return FALSE;
	}
	return TRUE;
}

static void describe(MPEGLAYER3WAVEFORMAT *out, DWORD rate, WORD channels, DWORD bitrate)
{
	memset(out, 0, sizeof *out);
	out->wfx.wFormatTag = WAVE_FORMAT_MPEGLAYER3, out->wfx.nChannels = channels, out->wfx.nSamplesPerSec = rate, out->wfx.nAvgBytesPerSec = bitrate / 8, out->wfx.nBlockAlign = 1;
	out->wfx.cbSize = MPEGLAYER3_WFX_EXTRA_BYTES;
	out->wID = MPEGLAYER3_ID_MPEG, out->fdwFlags = MPEGLAYER3_FLAG_PADDING_OFF, out->nFramesPerBlock = 1;
	out->nBlockSize = (WORD)((rate < 32000 ? 72 : 144) * bitrate / rate);
}
static WAVEFORMATEX pcm(DWORD rate, WORD channels, WORD bits)
{
	return (WAVEFORMATEX){WAVE_FORMAT_PCM, channels, rate, rate * channels * bits / 8, (WORD)(channels * bits / 8), bits, 0};
}

static void formats(HACMDRIVER open)
{
	ACMFORMATTAGDETAILSA tag = {.cbStruct = sizeof tag, .dwFormatTag = WAVE_FORMAT_MPEGLAYER3};
	note("tag %x", (int)acmFormatTagDetailsA(open, &tag, ACM_FORMATTAGDETAILSF_FORMATTAG));
	note(" index %d size %d formats %d support %x %s\n", (int)tag.dwFormatTagIndex, (int)tag.cbFormatSize, (int)tag.cStandardFormats, (int)tag.fdwSupport, tag.szFormatTag);
	tag = (ACMFORMATTAGDETAILSA){.cbStruct = sizeof tag, .dwFormatTag = WAVE_FORMAT_PCM};
	note("plain %x", (int)acmFormatTagDetailsA(open, &tag, ACM_FORMATTAGDETAILSF_FORMATTAG));
	note(" index %d formats %d support %x\n", (int)tag.dwFormatTagIndex, (int)tag.cStandardFormats, (int)tag.fdwSupport);
	for (DWORD index = 0; index < tag.cStandardFormats; ++index) {
		WAVEFORMATEX out = {.wFormatTag = WAVE_FORMAT_PCM};
		ACMFORMATDETAILSA about = {.cbStruct = sizeof about, .dwFormatIndex = index, .dwFormatTag = WAVE_FORMAT_PCM, .pwfx = &out, .cbwfx = sizeof out};
		const MMRESULT status = acmFormatDetailsA(open, &about, ACM_FORMATDETAILSF_INDEX);
		note("%d %x %d %d %d\n", (int)index, (int)status, (int)out.nSamplesPerSec, out.nChannels, out.wBitsPerSample);
	}
	static const struct { DWORD rate, bitrate; WORD channels; } tried[] = {{44100, 128000, 2}, {44100, 320000, 2}, {44100, 8000, 1}, {22050, 56000, 2}, {8000, 8000, 1}, {11025, 16000, 1}, {12345, 64000, 1}, {48000, 128000, 3}, {32000, 64000, 2}};
	for (int at = 0; at < (int)ARRAYSIZE(tried); ++at) {
		MPEGLAYER3WAVEFORMAT in;
		BYTE room[64] = {0};
		WAVEFORMATEX *const out = (WAVEFORMATEX *)room;
		describe(&in, tried[at].rate, tried[at].channels, tried[at].bitrate);
		ACMFORMATDETAILSA about = {.cbStruct = sizeof about, .dwFormatTag = WAVE_FORMAT_MPEGLAYER3, .pwfx = &in.wfx, .cbwfx = sizeof in};
		note("format %d", at);
		note(" %x %s", (int)acmFormatDetailsA(open, &about, ACM_FORMATDETAILSF_FORMAT), about.szFormat);
		note(" suggest %x", (int)acmFormatSuggest(open, &in.wfx, out, sizeof room, 0));
		note(" %x %d %d %d", out->wFormatTag, (int)out->nSamplesPerSec, out->nChannels, out->wBitsPerSample);
		*out = (WAVEFORMATEX){.wFormatTag = WAVE_FORMAT_PCM, .wBitsPerSample = 8};
		note(" eight %x", (int)acmFormatSuggest(open, &in.wfx, out, sizeof room, ACM_FORMATSUGGESTF_WFORMATTAG | ACM_FORMATSUGGESTF_WBITSPERSAMPLE));
		note(" %d %d %d\n", (int)out->nSamplesPerSec, out->nChannels, out->wBitsPerSample);
	}
	MPEGLAYER3WAVEFORMAT in;
	WAVEFORMATEX from = pcm(44100, 2, 16);
	HACMSTREAM stream;
	describe(&in, 44100, 2, 128000);
	note("query back %x", (int)acmStreamOpen(&stream, open, &from, &in.wfx, NULL, 0, 0, ACM_STREAMOPENF_QUERY));
	static const struct { DWORD rate; WORD channels, bits; } wanted[] = {{44100, 2, 16}, {44100, 1, 16}, {22050, 2, 16}, {11025, 1, 8}, {48000, 2, 16}, {44100, 2, 8}, {44100, 1, 8}, {22050, 1, 8}, {8000, 2, 16}, {88200, 2, 16}, {44100, 2, 24}};
	for (int at = 0; at < (int)ARRAYSIZE(wanted); ++at) {
		from = pcm(wanted[at].rate, wanted[at].channels, wanted[at].bits);
		note(" %x", (int)acmStreamOpen(&stream, open, &in.wfx, &from, NULL, 0, 0, ACM_STREAMOPENF_QUERY));
	}
	from = pcm(44100, 2, 16);
	/* The parts of the format it minds. */
	for (int change = 0; change < 9; ++change) {
		describe(&in, 44100, 2, 128000);
		switch (change) {
		case 0: in.wID = MPEGLAYER3_ID_UNKNOWN; break;
		case 1: in.wID = MPEGLAYER3_ID_CONSTANTFRAMESIZE; break;
		case 2: in.fdwFlags = MPEGLAYER3_FLAG_PADDING_ISO; break;
		case 3: in.nBlockSize = 100; break;
		case 4: in.nFramesPerBlock = 4; break;
		case 5: in.wfx.nBlockAlign = 417; break;
		case 6: in.wfx.nAvgBytesPerSec = 1; break;
		case 7: in.wfx.wBitsPerSample = 16; break;
		default: in.wfx.cbSize = 0; break;
		}
		note(" change %d %x", change, (int)acmStreamOpen(&stream, open, &in.wfx, &from, NULL, 0, 0, ACM_STREAMOPENF_QUERY));
	}
	note("\n");
	/* One channel into two, and the other half rates. */
	describe(&in, 22050, 1, 40000);
	static const struct { DWORD rate; WORD channels; } others[] = {{22050, 2}, {11025, 1}, {5512, 1}, {5513, 1}, {44100, 1}};
	for (int at = 0; at < (int)ARRAYSIZE(others); ++at) {
		from = pcm(others[at].rate, others[at].channels, 16);
		note(" %x", (int)acmStreamOpen(&stream, open, &in.wfx, &from, NULL, 0, 0, ACM_STREAMOPENF_QUERY));
	}
	/* Suggestions that ask for something. */
	static const struct { DWORD rate; WORD channels, how; } asked[] = {{22050, 2, 1}, {44100, 1, 2}, {11025, 1, 3}, {48000, 2, 1}, {44100, 3, 2}};
	describe(&in, 44100, 2, 128000);
	for (int at = 0; at < (int)ARRAYSIZE(asked); ++at) {
		from = (WAVEFORMATEX){.nSamplesPerSec = asked[at].rate, .nChannels = asked[at].channels};
		note(" ask %x", (int)acmFormatSuggest(open, &in.wfx, &from, sizeof from, (asked[at].how & 1 ? ACM_FORMATSUGGESTF_NSAMPLESPERSEC : 0) | (asked[at].how & 2 ? ACM_FORMATSUGGESTF_NCHANNELS : 0)));
		note(" %d %d %d", (int)from.nSamplesPerSec, from.nChannels, from.wBitsPerSample);
	}
	note("\n");
}
