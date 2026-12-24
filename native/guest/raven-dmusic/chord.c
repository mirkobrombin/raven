/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: the time signature and the harmony that the notes of a style follow. */
#include "play.h"

MUSIC_TIME beat_of(const DMUS_TIMESIGNATURE *signature)
{
	/* A beat of 0 stands for one of 256. */
	return max(DMUS_PPQ * 4 / (signature->bBeat ? signature->bBeat : 256), 1);
}

MUSIC_TIME grid_of(const DMUS_TIMESIGNATURE *signature) { return max(beat_of(signature) / max(signature->wGridsPerBeat, 1), 1); }
MUSIC_TIME measure_of(const DMUS_TIMESIGNATURE *signature) { return beat_of(signature) * max(signature->bBeatsPerMeasure, 1); }

/* The tones of a pattern are bits, the root being the first; a pattern goes on from one octave to the next. */
static int tone_of(DWORD pattern, int number)
{
	int count = 0, bit, octaves;
	pattern &= 0xffffff;
	if (!(pattern & 0xfff000))
		pattern |= pattern << 12;
	if (!pattern)
		return number;
	for (bit = 0; bit < 24; ++bit)
		count += pattern >> bit & 1;
	octaves = number / count;
	number %= count;
	for (bit = 0; bit < 24; ++bit)
		if (pattern >> bit & 1 && !number--)
			break;
	return octaves * 24 + bit;
}

/* The tone of a scale some steps above a tone. */
static int step_above(DWORD scale, int tone, int steps)
{
	scale &= 0xfff;
	if (!scale)
		return tone + steps;
	while (steps > 0)
		if (scale >> (++tone % 12) & 1)
			--steps;
	return tone;
}

static const DMUS_SUBCHORD *level_of(const DMUS_CHORD_KEY *chord, BYTE level)
{
	const DWORD count = min(chord->bSubChordCount, DMUS_MAXSUBCHORD);
	DWORD index;
	for (index = 0; index < count; ++index)
		if (chord->SubChordList[index].dwLevels >> level & 1)
			return &chord->SubChordList[index];
	return &chord->SubChordList[0];
}

HRESULT note_of(WORD value, const DMUS_CHORD_KEY *chord, BYTE mode, BYTE level, BYTE *out)
{
	/* A value has an octave, a tone of the chord, steps of the scale above it and half tones. */
	const int octave = (short)value >> 12, tone = value >> 8 & 15, steps = value >> 4 & 15;
	const int half = (int)((value & 15) ^ 8) - 8;
	const DMUS_SUBCHORD *sub;
	int note, root = 0;
	if (mode == DMUS_PLAYMODE_NONE) {
		note = value;
	} else {
		sub = level_of(chord, level);
		if (mode & DMUS_PLAYMODE_CHORD_ROOT)
			root = sub->bChordRoot;
		else if (mode & DMUS_PLAYMODE_KEY_ROOT)
			root = chord->bKey;
		if (!(mode & (DMUS_PLAYMODE_CHORD_INTERVALS | DMUS_PLAYMODE_SCALE_INTERVALS))) {
			note = value + root;
		} else if (mode & DMUS_PLAYMODE_CHORD_INTERVALS) {
			/* The steps are those of the scale of the chord, counted from the root of that. */
			const int base = tone_of(sub->dwChordPattern, tone), shift = ((mode & DMUS_PLAYMODE_CHORD_ROOT ? sub->bChordRoot : 0) - sub->bScaleRoot + 24) % 12;
			note = octave * 12 + root + (steps ? step_above(sub->dwScalePattern, base + shift, steps) - shift : base) + half;
		} else {
			note = octave * 12 + root + tone_of(chord->dwScale ? chord->dwScale : sub->dwScalePattern, tone * 2 + steps) + half;
		}
	}
	/* What is out of reach moves by octaves. */
	if (note < 0 || note > 127) {
		if (mode == DMUS_PLAYMODE_NONE)
			return DMUS_S_OVER_CHORD;
		while (note < 0)
			note += 12;
		while (note > 127)
			note -= 12;
	}
	*out = (BYTE)note;
	return S_OK;
}

HRESULT value_of(BYTE note, const DMUS_CHORD_KEY *chord, BYTE mode, BYTE level, WORD *out)
{
	DWORD best = ~0u;
	int octave, tone, steps, half;
	if (mode == DMUS_PLAYMODE_NONE) {
		*out = note;
		return S_OK;
	}
	if (!(mode & (DMUS_PLAYMODE_CHORD_INTERVALS | DMUS_PLAYMODE_SCALE_INTERVALS))) {
		const int root = mode & DMUS_PLAYMODE_CHORD_ROOT ? level_of(chord, level)->bChordRoot : chord->bKey;
		*out = (WORD)max(note - root, 0);
		return S_OK;
	}
	/* The plainest value that gives the note: without half tones, then without steps of the scale. */
	for (octave = -1; octave < 11; ++octave)
		for (tone = 0; tone < 8; ++tone)
			for (steps = 0; steps < 8; ++steps)
				for (half = -1; half <= 1; ++half) {
					const WORD value = (WORD)(octave << 12 | tone << 8 | steps << 4 | (half & 15));
					const DWORD cost = (half ? 64u : 0u) + (DWORD)steps * 8 + (DWORD)tone;
					BYTE made;
					if (cost < best && note_of(value, chord, mode, level, &made) == S_OK && made == note) {
						best = cost;
						*out = value;
					}
				}
	return best == ~0u ? DMUS_E_CANNOT_CONVERT : S_OK;
}
