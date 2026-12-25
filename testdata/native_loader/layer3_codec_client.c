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
