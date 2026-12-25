/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* A wave of XACT: one source voice that plays the samples of a bank, all at once from memory, or a piece at a time from a file. */
#include "xact_private.h"
#include <math.h>

#define SECTOR 2048u
#define LEAST_PIECE 0x4000u
#define MOST_RATIO 4.0f
#define CENTS_IN_OCTAVE 1200.0f
/* What the block of a format of eight bits leaves out for ADPCM. */
#define ADPCM_HEADER 22
#define COEFFICIENTS 7

static const float filter_open = 1;

/* The methods of the voices as XAudio2 2.9 has them, whichever version the program's engine is of. */
#define VOICE(self, method, ...) source_voice_vtbl.method((self)->voice, ##__VA_ARGS__)

static xact_wave *wave_of(xact_wave_face *face) { return CONTAINING_RECORD(face, xact_wave, face); }
static xact_wave *of_callback(IXAudio2VoiceCallback *callback) { return CONTAINING_RECORD(callback, xact_wave, callback); }

/* ---- formats ---- */

typedef struct adpcm_format {
	WAVEFORMATEX format;
	WORD samples, count;
	short pairs[COEFFICIENTS][2];
} adpcm_format;

static UINT32 block_bytes(xact_wave_format format)
{
	return FORMAT_KIND(format) == WAVE_ADPCM ? (FORMAT_BLOCK(format) + ADPCM_HEADER) * FORMAT_CHANNELS(format) : FORMAT_CHANNELS(format) << FORMAT_WIDE(format);
}

static UINT32 block_samples(xact_wave_format format) { return FORMAT_KIND(format) == WAVE_ADPCM ? (FORMAT_BLOCK(format) + ADPCM_HEADER - 6) * 2 : 1; }

UINT32 wave_length(const xact_entry *entry)
{
	const UINT32 bytes = block_bytes(entry->format);
	if (entry->duration >> 4)
		return entry->duration >> 4;
	return bytes && FORMAT_KIND(entry->format) != WAVE_WMA ? entry->play.length / bytes * block_samples(entry->format) : 0;
}

/* The five low bits of the block of a wave of WMA choose the one, the others the other. */
static const WORD wma_blocks[] = {929, 1487, 1280, 2230, 8917, 8192, 4459, 5945, 2304, 1536, 1485, 1008, 2731, 4096, 6827, 5462, 1280};
static const WORD wma_rates[] = {12000, 24000, 4000, 6000, 8000, 20000, 2500};

UINT32 wma_block_code(UINT32 block, UINT32 rate)
{
	for (UINT32 at = 0; at < ARRAYSIZE(wma_blocks); ++at)
		for (UINT32 number = 0; number < ARRAYSIZE(wma_rates) && wma_blocks[at] == block; ++number)
			if (wma_rates[number] == rate)
				return at | number << 5;
	return XACT_NONE;
}

UINT32 wma_packets(const xact_entry *entry)
{
	const UINT32 block = FORMAT_BLOCK(entry->format) & 0x1f;
	return FORMAT_KIND(entry->format) == WAVE_WMA && block < ARRAYSIZE(wma_blocks) ? entry->play.length / wma_blocks[block] : 0;
}
