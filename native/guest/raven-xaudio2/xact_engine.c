/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The engines of XACT 2.0 to 3.7: what a program begins with. It has the settings of a project, the XAudio2 engine its waves play on, the thread that moves its cues on,
 * and the notices the program asked for. */
#include "xact_private.h"
#include <stddef.h>

#define TICK 10
#define FOUR(a, b, c, d) ((UINT32)(BYTE)(a) | (UINT32)(BYTE)(b) << 8 | (UINT32)(BYTE)(c) << 16 | (UINT32)(BYTE)(d) << 24)
/* A wave of a file this library reads whole is not longer. */
#define MOST_FILE 0x40000000

static xact_engine *engine_of(xact_engine_face *face) { return CONTAINING_RECORD(face, xact_engine, face); }

UINT32 now_in_ms(void)
{
	LARGE_INTEGER count, rate;
	QueryPerformanceCounter(&count);
	QueryPerformanceFrequency(&rate);
	return (UINT32)(count.QuadPart / rate.QuadPart * 1000 + count.QuadPart % rate.QuadPart * 1000 / rate.QuadPart);
}

float any_number(xact_engine *engine)
{
	engine->random ^= engine->random << 13;
	engine->random ^= engine->random >> 17;
	engine->random ^= engine->random << 5;
	return (float)(engine->random >> 8) / 0x1000000;
}

/* ---- notices ---- */

static BOOL is_of_wave(BYTE type) { return type >= NOTICE_WAVE_PREPARED && type <= NOTICE_WAVE_DESTROYED; }
/* What the thread of the engine tells: how far what plays has come. The rest the program hears from its own calls. */
static BOOL is_progress(BYTE type)
{
	return type == NOTICE_WAVE_PLAY || type == NOTICE_WAVE_STOP || type == NOTICE_WAVE_LOOPED || type == NOTICE_CUE_STOP || type == NOTICE_MARKER;
}

/* What a notice is about, by the members its type has. */
static xact_wanted_notice about(const xact_notice *notice)
{
	xact_wanted_notice of = {.type = notice->type, .cue_index = XACT_NONE, .wave_index = XACT_NONE};
	if (is_of_wave(notice->type)) {
		of.wave_bank = notice->wave.bank;
		of.wave_index = notice->wave.index;
		of.sound_bank = notice->wave.sound_bank;
		of.cue_index = notice->wave.cue_index;
		of.cue = notice->wave.cue;
		of.wave = notice->wave.wave;
	} else if (notice->type == NOTICE_LOCAL_VARIABLE) {
		of.sound_bank = notice->variable.bank;
		of.cue_index = notice->variable.cue_index;
		of.cue = notice->variable.cue;
	} else if (notice->type <= NOTICE_MARKER) {
		of.sound_bank = notice->cue.bank;
		of.cue_index = notice->cue.index;
		of.cue = notice->cue.cue;
	} else if (notice->type == NOTICE_SOUND_BANK_DESTROYED)
		of.sound_bank = notice->sound_bank;
	else if (notice->type != NOTICE_GLOBAL_VARIABLE)
		of.wave_bank = notice->wave_bank;
	return of;
}

/* A filter that has nothing to do with the type of the notice does not count, nor does the place of a cue or a wave in no bank. */
static BOOL fits(const xact_wanted_notice *wanted, const xact_wanted_notice *of)
{
	const BYTE type = of->type;
	const BOOL cue = type <= NOTICE_MARKER || type == NOTICE_LOCAL_VARIABLE || is_of_wave(type), wave = is_of_wave(type);
	const BOOL sounds = cue || type == NOTICE_SOUND_BANK_DESTROYED, waves = !sounds && type != NOTICE_GLOBAL_VARIABLE;
	if (wanted->type != type || (sounds && wanted->sound_bank && wanted->sound_bank != of->sound_bank) || ((wave || waves) && wanted->wave_bank && wanted->wave_bank != of->wave_bank))
		return FALSE;
	if (cue && ((wanted->cue && wanted->cue != of->cue) || (wanted->sound_bank && wanted->cue_index != XACT_NONE && wanted->cue_index != of->cue_index)))
		return FALSE;
	return !wave || !((wanted->wave && wanted->wave != of->wave) || (wanted->wave_bank && wanted->wave_index != XACT_NONE && wanted->wave_index != of->wave_index));
}

/* A notice goes to the last that asked for it, and who asked for but one is then forgotten. */
static void deliver(xact_engine *engine, xact_notice *notice)
{
	const xact_wanted_notice of = about(notice);
	for (wanted_notice **at = &engine->wanted; *at; at = &(*at)->next) {
		wanted_notice *const found = *at;
		if (!fits(&found->wanted, &of))
			continue;
		notice->context = found->wanted.context;
		notice->time = now_in_ms() & MAXLONG;
		if (!(found->wanted.flags & NOTICE_PERSISTS)) {
			*at = found->next;
			HeapFree(GetProcessHeap(), 0, found);
		}
		engine->callback(notice);
		return;
	}
}

static void deliver_pending(xact_engine *engine, const xact_wanted_notice *only)
{
	pending_notice **at = &engine->pending;
	while (*at) {
		pending_notice *const next = *at;
		if (only) {
			const xact_wanted_notice of = about(&next->notice);
			if (!(only->cue ? of.cue == only->cue : only->wave ? of.wave == only->wave : only->sound_bank ? of.sound_bank == only->sound_bank : of.wave_bank == only->wave_bank)) {
				at = &next->next;
				continue;
			}
		}
		*at = next->next;
		if (engine->last_pending == &next->next)
			engine->last_pending = at;
		deliver(engine, &next->notice);
		HeapFree(GetProcessHeap(), 0, next);
		/* The program may have had the engine do more in the meantime. */
		at = &engine->pending;
	}
}

void tell_later(xact_engine *engine, const xact_notice *notice)
{
	pending_notice *const made = engine->callback ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made) : NULL;
	if (!made)
		return;
	made->notice = *notice;
	*engine->last_pending = made;
	engine->last_pending = &made->next;
}

/* The program hears at once, on its own thread, of what it did itself; whatever is yet to be told about that comes first, while it is still there. */
void tell(xact_engine *engine, xact_notice *notice)
{
	if (!engine->callback)
		return;
	if (engine->moving) {
		tell_later(engine, notice);
		return;
	}
	const xact_wanted_notice of = about(notice);
	deliver_pending(engine, &of);
	deliver(engine, notice);
}

void tell_cue(xact_cue *cue, BYTE type, DWORD marker)
{
	xact_notice made = {.type = type, .cue = {cue->index, &cue->bank->face, &cue->face, marker}};
	if (is_progress(type))
		tell_later(cue->bank->engine, &made);
	else
		tell(cue->bank->engine, &made);
}

void tell_wave(xact_wave *wave, BYTE type)
{
	xact_notice made = {.type = type, .wave = {wave->bank ? &wave->bank->face : NULL, wave->index, XACT_NONE, NULL, NULL, &wave->face}};
	if (wave->cue) {
		made.wave.cue_index = wave->cue->index;
		made.wave.sound_bank = &wave->cue->bank->face;
		made.wave.cue = &wave->cue->face;
	}
	if (is_progress(type))
		tell_later(wave->engine, &made);
	else
		tell(wave->engine, &made);
}

/* ---- the reverb ---- */

/* The parameters of a preset in their order in the file. */
enum { REFLECTIONS_DELAY, REVERB_DELAY, POSITION_LEFT, POSITION_RIGHT, MATRIX_LEFT, MATRIX_RIGHT, EARLY_DIFFUSION, LATE_DIFFUSION, LOW_GAIN, LOW_CUTOFF, HIGH_GAIN, HIGH_CUTOFF, REAR_DELAY, ROOM_FREQUENCY,
	ROOM_MAIN, ROOM_HF, REFLECTIONS_GAIN, REVERB_GAIN, DECAY_TIME, DENSITY, ROOM_SIZE, WET_DRY_MIX, REVERB_PARAMETERS };
