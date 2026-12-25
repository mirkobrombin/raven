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

static void set_reverb(xact_engine *engine)
{
	const settings *const project = &engine->settings;
	float value[REVERB_PARAMETERS];
	if (!engine->reverb || project->presets[0].count < REVERB_PARAMETERS)
		return;
	const effect_parameter *const from = project->presets[0].parameters;
	for (UINT32 at = 0; at < REVERB_PARAMETERS; ++at)
		value[at] = from[at].value;
	for (UINT32 at = 0; at < project->curve_count; ++at) {
		const curve *const its = project->curves + at;
		const UINT32 parameter = its->parameter - CURVE_EFFECT;
		if (its->parameter >= CURVE_EFFECT && parameter < REVERB_PARAMETERS && !(project->variables[its->variable].flags & VARIABLE_OF_CUE))
			value[parameter] = max(from[parameter].low, min(from[parameter].high, curve_at(its, project->variables[its->variable].value)));
	}
	if (!memcmp(value, engine->reverb_values, sizeof value))
		return;
	memcpy(engine->reverb_values, value, sizeof value);
	const reverb_parameters set = {.wet_dry_mix = value[WET_DRY_MIX], .reflections_delay = (UINT32)value[REFLECTIONS_DELAY], .reverb_delay = (BYTE)value[REVERB_DELAY], .rear_delay = (BYTE)value[REAR_DELAY],
		.side_delay = (BYTE)value[REAR_DELAY], .position_left = (BYTE)value[POSITION_LEFT], .position_right = (BYTE)value[POSITION_RIGHT], .matrix_left = (BYTE)value[MATRIX_LEFT],
		.matrix_right = (BYTE)value[MATRIX_RIGHT], .early_diffusion = (BYTE)value[EARLY_DIFFUSION], .late_diffusion = (BYTE)value[LATE_DIFFUSION], .low_eq_gain = (BYTE)value[LOW_GAIN],
		.low_eq_cutoff = (BYTE)value[LOW_CUTOFF], .high_eq_gain = (BYTE)value[HIGH_GAIN], .high_eq_cutoff = (BYTE)value[HIGH_CUTOFF], .room_filter_frequency = value[ROOM_FREQUENCY],
		.room_filter_main = value[ROOM_MAIN], .room_filter_hf = value[ROOM_HF], .reflections_gain = value[REFLECTIONS_GAIN], .reverb_gain = value[REVERB_GAIN], .decay_time = value[DECAY_TIME],
		.density = value[DENSITY], .room_size = value[ROOM_SIZE]};
	effect_set_parameters((IXAudio2Voice *)engine->reverb, 0, &set, sizeof set, XAUDIO2_COMMIT_NOW);
}

/* One channel in, and out what the reverb makes of the speakers there are. */
static HRESULT make_reverb(xact_engine *engine)
{
	IUnknown *effect;
	HRESULT status = CreateAudioReverb(&effect);
	if (FAILED(status))
		return status;
	XAUDIO2_EFFECT_DESCRIPTOR descriptor = {effect, TRUE, engine->mastering->channels == 6 ? 6 : 1};
	const XAUDIO2_EFFECT_CHAIN chain = {1, &descriptor};
	XAUDIO2_SEND_DESCRIPTOR to = {0, &engine->mastering->iface.voice};
	const XAUDIO2_VOICE_SENDS sends = {1, &to};
	status = IXAudio2_CreateSubmixVoice(&engine->audio->IXAudio2_iface, &engine->reverb, 1, engine->mastering->rate, 0, 0, &sends, &chain);
	IUnknown_Release(effect);
	return status;
}

/* ---- the clock ---- */

/* What has ended goes only when the program has the engine do its work. */
static void move_all(xact_engine *engine, BOOL clean)
{
	engine->moving = TRUE;
	set_reverb(engine);
	for (xact_sound_bank *bank = engine->sound_banks; bank; bank = bank->next)
		for (xact_cue *each = bank->playing, *next; each; each = next) {
			move_cue(each);
			next = each->next;
			if (clean && each->unowned && each->state & XACT_STOPPED)
				destroy_cue(each);
			else if (clean)
				clean_cue(each);
		}
	for (xact_wave *each = engine->waves, *next; each; each = next) {
		next = each->next;
		if (each->cue)
			continue;
		move_wave(each);
		if (clean && each->unowned && each->state & XACT_STOPPED)
			destroy_wave(each);
	}
	engine->moving = FALSE;
	deliver_pending(engine, NULL);
}

/* It leaves out a turn rather than wait for a program that is inside the engine, which may be ending this very thread. */
static DWORD WINAPI keep_moving(void *context)
{
	xact_engine *const engine = context;
	while (WaitForSingleObject(engine->quit, TICK) == WAIT_TIMEOUT)
		if (TryEnterCriticalSection(&engine->lock)) {
			move_all(engine, FALSE);
			LeaveCriticalSection(&engine->lock);
		}
	return 0;
}

/* ---- beginning and ending ---- */
