/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The cues of a sound bank and the sounds they play: which of its sounds a cue takes, the events of the tracks at their times, how loud and how high each wave is, and
 * what gives way when there are too many. */
#include "xact_private.h"
#include <math.h>

#define DEFAULT_Q 1.0f
/* What a byte of a track's filter counts of its quality. */
#define Q_STEPS 3.0f
#define SECOND 1000
/* The time since something that has not been. */
#define NOT_YET -1.0f
#define OCTAVE_BELOW -1200

static xact_cue *cue_of(xact_cue_face *face) { return CONTAINING_RECORD(face, xact_cue, face); }
static xact_sound_bank *sounds_of(xact_sound_bank_face *face) { return CONTAINING_RECORD(face, xact_sound_bank, face); }
static float factor_of(float hundredths) { return powf(10, hundredths / 2000); }

/* ---- choosing ---- */

static WORD pick(xact_engine *engine, UINT32 order, UINT32 count, UINT32 last, odds *first, SIZE_T size)
{
#define ODDS(at) ((odds *)((BYTE *)first + (at) * size))
	UINT32 sum = 0, open = 0;
	if (order == ORDER_FROM_FIRST && last == XACT_NONE)
		return 0;
	if (order <= ORDER_FROM_ANY && last != XACT_NONE)
		return (WORD)((last + 1) % count);
	const BOOL not_last = order >= ANY_BUT_LAST && count > 1;
	for (int round = 0; round < 2 && !open; ++round) {
		for (UINT32 at = 0; at < count; ++at) {
			if (round)
				ODDS(at)->taken = FALSE;
			if ((not_last && at == last) || (order == SHUFFLED && ODDS(at)->taken))
				continue;
			sum += ODDS(at)->weight;
			++open;
		}
	}
	/* Choices of no weight at all are all alike. */
	UINT32 left = (UINT32)(any_number(engine) * (sum ? sum : open));
	for (UINT32 at = 0; at < count; ++at) {
		if ((not_last && at == last) || (order == SHUFFLED && ODDS(at)->taken))
			continue;
		const UINT32 part = sum ? ODDS(at)->weight : 1;
		if (left < part) {
			ODDS(at)->taken = order == SHUFFLED;
			return (WORD)at;
		}
		left -= part;
	}
	return 0;
#undef ODDS
}

static float between(xact_engine *engine, float low, float high) { return low + any_number(engine) * (high - low); }

/* ---- variables ---- */

static BOOL named(const variable *of, const char *name) { return !strcmp(of->name, name); }

static float value_of(const xact_cue *self, UINT32 index)
{
	const settings *const project = &self->bank->engine->settings;
	const variable *const of = project->variables + index;
	const live_sound *const live = self->sound;
	if (!(of->flags & VARIABLE_OF_CUE))
		return of->value;
	if (named(of, "NumCueInstances"))
		return self->data->instances;
	if (named(of, "AttackTime"))
		return live && self->state & XACT_PLAYING ? (float)(self->elapsed - live->begun) : NOT_YET;
	if (named(of, "ReleaseTime"))
		return live && live->state == SOUND_RELEASES ? (float)(self->elapsed - live->fade_start) : NOT_YET;
	return self->variables[index];
}

/* ---- waves ---- */

static BOOL is_wave(const event *of) { return of->type == EVENT_WAVE || of->type == EVENT_WAVES || of->type == EVENT_WAVE_VARIED || of->type == EVENT_WAVES_VARIED; }

/* Whether the next loop of an event is not the same as this one, so that the voice cannot loop by itself. */
static BOOL changes_on_loop(const event *of) { return (of->wave.another_on_loop && of->wave.count > 1) || of->wave.varies & (VARIES_PITCH_AGAIN | VARIES_VOLUME_AGAIN | VARIES_FILTER_AGAIN); }
