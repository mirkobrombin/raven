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

/* The wave an event plays next, with what varies drawn anew when it is the first or when each loop has its own. */
static HRESULT draw_wave(xact_cue *self, live_sound *live, UINT32 track_at, UINT32 event_at, BOOL again, UINT32 offset)
{
	xact_engine *const engine = self->bank->engine;
	const track *const its_track = live->of->tracks + track_at;
	event *const its_event = its_track->events + event_at;
	live_event *const mine = live->tracks[track_at].events + event_at;
	const WORD varies = its_event->wave.varies;
	if (!again || its_event->wave.another_on_loop)
		its_event->wave.last = mine->choice = its_event->wave.count > 1 ? pick(engine, its_event->wave.order, its_event->wave.count, its_event->wave.last, &its_event->wave.choices->odds, sizeof(choice)) : 0;
	const choice *const chosen = its_event->wave.choices + mine->choice;
	xact_wave_bank *const from = chosen->bank < self->bank->wave_bank_count ? bank_named(engine, self->bank->wave_banks[chosen->bank]) : NULL;
	if (!from)
		return XACT_NO_WAVE_BANK;
	if (!again) {
		mine->pitch = live->of->pitch;
		mine->volume = live->of->volume * its_track->volume;
		mine->frequency = its_track->frequency;
		mine->q = its_track->q ? its_track->q / Q_STEPS : DEFAULT_Q;
	}
	if (varies & VARIES_PITCH && (!again || varies & VARIES_PITCH_AGAIN)) {
		const float drawn = between(engine, its_event->wave.low_pitch, its_event->wave.high_pitch);
		mine->pitch = drawn + (again && varies & VARIES_PITCH_BY ? mine->pitch : live->of->pitch);
	}
	if (varies & VARIES_VOLUME && (!again || varies & VARIES_VOLUME_AGAIN)) {
		const float drawn = between(engine, its_event->wave.low_volume, its_event->wave.high_volume);
		mine->volume = drawn * (again && varies & VARIES_VOLUME_BY ? mine->volume : live->of->volume * its_track->volume);
	}
	if (varies & VARIES_FILTER && (!again || varies & VARIES_FILTER_AGAIN)) {
		mine->frequency = between(engine, its_event->wave.low_frequency, its_event->wave.high_frequency) + (again && varies & VARIES_FREQUENCY_BY ? mine->frequency : 0);
		mine->q = between(engine, its_event->wave.low_q, its_event->wave.high_q) + (again && varies & VARIES_Q_BY ? mine->q : 0);
	}
	const HRESULT status = wave_of_bank(from, chosen->wave, XACT_UNITS_MS, offset, changes_on_loop(its_event) ? 0 : its_event->wave.loops, its_track->filter != NO_FILTER, live->of->presets.count != 0, &mine->wave);
	if (SUCCEEDED(status)) {
		mine->wave->cue = self;
		if (self->sends)
			source_voice_vtbl.SetOutputVoices(mine->wave->voice, self->sends);
		if (self->matrix)
			set_wave_matrix(mine->wave, self->matrix_from, self->matrix_to, self->matrix);
		if (mine->wave->state & XACT_PREPARED)
			tell_wave(mine->wave, NOTICE_WAVE_PREPARED);
	}
	return status;
}

/* ---- sounds ---- */

/* Its waves stop, but stay. */
static void silence(xact_cue *self, live_sound *live)
{
	settings *const project = &self->bank->engine->settings;
	if (!live || live->over)
		return;
	live->over = TRUE;
	for (UINT32 at = 0; at < live->of->track_count; ++at)
		for (UINT32 number = 0; number < live->of->tracks[at].count; ++number)
			if (live->tracks[at].events[number].wave)
				stop_wave(live->tracks[at].events[number].wave, TRUE);
	if (live->category != XACT_NONE)
		--project->categories[live->category].instances;
	live->category = XACT_NONE;
}

static void end_sound(xact_cue *self, live_sound **of)
{
	live_sound *const gone = *of;
	settings *const project = &self->bank->engine->settings;
	if (!gone)
		return;
	*of = NULL;
	for (UINT32 at = 0; at < gone->of->track_count; ++at) {
		for (UINT32 number = 0; number < gone->of->tracks[at].count; ++number)
			if (gone->tracks[at].events && gone->tracks[at].events[number].wave)
				destroy_wave(gone->tracks[at].events[number].wave);
		HeapFree(GetProcessHeap(), 0, gone->tracks[at].events);
	}
	if (gone->category != XACT_NONE)
		--project->categories[gone->category].instances;
	HeapFree(GetProcessHeap(), 0, gone);
}

static HRESULT make_sound(xact_cue *self, UINT32 choice_at)
{
	sound *const of = self->data->choices[choice_at].sound;
	live_sound *const made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, FIELD_OFFSET(live_sound, tracks) + of->track_count * sizeof *made->tracks);
	HRESULT status = S_OK;
	if (!made)
		return E_OUTOFMEMORY;
	made->of = of;
	made->choice = (WORD)choice_at;
	made->category = XACT_NONE;
	made->begun = self->state & XACT_PLAYING ? self->elapsed : 0;
	self->sound = made;
	for (UINT32 at = 0; at < of->track_count && SUCCEEDED(status); ++at) {
		live_track *const live = made->tracks + at;
		live->volume = 1;
		if (!(live->events = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (of->tracks[at].count + 1) * sizeof *live->events)))
			status = E_OUTOFMEMORY;
		for (UINT32 number = 0; number < of->tracks[at].count && SUCCEEDED(status); ++number) {
			const event *const its = of->tracks[at].events + number;
			live_event *const mine = live->events + number;
			mine->time = its->time + (UINT32)(any_number(self->bank->engine) * its->random_time);
			if (is_wave(its)) {
				mine->loops_left = its->wave.loops;
				status = draw_wave(self, made, at, number, FALSE, self->elapsed - made->begun > mine->time ? self->elapsed - made->begun - mine->time : 0);
			} else if (its->type == EVENT_MARKER_AGAIN)
				mine->times_left = its->marker.times;
			else if (its->type == EVENT_PITCH_AGAIN || its->type == EVENT_VOLUME_AGAIN)
				mine->times_left = its->value.times;
		}
	}
	if (FAILED(status))
		end_sound(self, &self->sound);
	return status;
}

/* The sound for what the variable of an interactive cue is now, or XACT_NONE. */
static WORD choice_for_value(const xact_cue *self)
{
	const cue_data *const data = self->data;
	if (data->variable >= self->bank->engine->settings.variable_count)
		return XACT_NONE;
	const float value = value_of(self, data->variable);
	for (UINT32 at = 0; at < data->count; ++at)
		if (value >= data->choices[at].low && value <= data->choices[at].high)
			return (WORD)at;
	return XACT_NONE;
}

static void fade(xact_cue *self, int state, UINT32 length)
{
	self->sound->state = state;
	self->sound->fade_start = self->elapsed;
	self->sound->fade_length = length;
}

/* The longest that a curve of the time since its release still changes the volume of a sound. */
static UINT32 release_length(const xact_cue *self)
{
	const settings *const project = &self->bank->engine->settings;
	const sound *const of = self->sound->of;
	float longest = 0;
	for (UINT32 at = 0; at <= of->track_count; ++at) {
		const codes *const list = at ? &of->tracks[at - 1].curves : &of->curves;
		for (UINT32 number = 0; number < list->count; ++number)
			for (UINT32 each = 0; each < project->curve_count; ++each) {
				const curve *const its = project->curves + each;
				if (its->code == list->codes[number] && its->parameter == CURVE_VOLUME && its->count && named(project->variables + its->variable, "ReleaseTime"))
					longest = max(longest, its->points[its->count - 1].x);
			}
	}
	return (UINT32)longest;
}

/* ---- events ---- */

/* How many of a cue there are is a variable of each of them. */
static void tell_instances(xact_cue *self, BOOL later)
{
	xact_engine *const engine = self->bank->engine;
	for (UINT32 at = 0; at < engine->settings.variable_count; ++at)
		if (named(engine->settings.variables + at, "NumCueInstances")) {
			xact_notice made = {.type = NOTICE_LOCAL_VARIABLE, .variable = {self->index, &self->bank->face, &self->face, (WORD)at, self->data->instances, TRUE}};
			if (later)
				tell_later(engine, &made);
			else
				tell(engine, &made);
			return;
		}
}

/* One that never played has nothing to tell of its end. Its sounds stay with it. */
static void finish_cue(xact_cue *self)
{
	if (self->state & XACT_STOPPED)
		return;
	silence(self, self->leaving);
	silence(self, self->sound);
	self->state = XACT_STOPPED;
	if (!self->counted)
		return;
	self->counted = FALSE;
	--self->data->instances;
	tell_instances(self, TRUE);
	tell_cue(self, NOTICE_CUE_STOP, 0);
}

static void stop_track(live_track *live, UINT32 count, BOOL at_once)
{
	for (UINT32 at = 0; at < count; ++at) {
		live->events[at].done = TRUE;
		live->events[at].loops_left = 0;
		if (live->events[at].wave)
			stop_wave(live->events[at].wave, at_once);
	}
}

/* A stop as its maker meant it: with the fade of the cue, or the release of its sound, or with neither at once. */
static void stop_gently(xact_cue *self)
{
	const UINT32 release = release_length(self);
	if (self->sound->state >= SOUND_FADES_OUT)
		return;
	self->state |= XACT_STOPPING;
	if (self->data->fade_out)
		fade(self, SOUND_FADES_OUT, self->data->fade_out);
	else
		fade(self, release ? SOUND_RELEASES : SOUND_FADES_OUT, release);
}

/* The values of a ramp and of a repeated event follow the clock; the others are set once. TRUE when the event is over. */
static BOOL set_value(xact_cue *self, live_track *live, const event *of, live_event *mine, UINT32 since)
{
	const BOOL pitch = of->type == EVENT_PITCH || of->type == EVENT_PITCH_AGAIN;
	float value = of->value.first;
	if (of->value.is_ramp)
		value += of->value.slope * min(since - mine->time, of->value.duration) / SECOND;
	else if (of->value.is_random)
		value = between(self->bank->engine, of->value.first, of->value.second);
	if (pitch)
		live->pitch = of->value.adds ? live->pitch + value : value;
	else
		live->volume = of->value.adds ? live->volume * factor_of(value) : factor_of(value);
	if (of->value.is_ramp)
		return since - mine->time >= of->value.duration;
	if (!mine->times_left)
		return TRUE;
	if (mine->times_left != XACT_NONE)
		--mine->times_left;
	mine->time += max(of->value.every, 1);
	return FALSE;
}

static void run_event(xact_cue *self, UINT32 track_at, UINT32 event_at, UINT32 since)
{
	live_sound *const live = self->sound;
	const event *const of = live->of->tracks[track_at].events + event_at;
	live_event *const mine = live->tracks[track_at].events + event_at;
	switch (of->type) {
	case EVENT_STOP:
		mine->done = TRUE;
		if (!of->stop.whole_cue)
			stop_track(live->tracks + track_at, live->of->tracks[track_at].count, of->stop.at_once);
		else if (of->stop.at_once)
			for (UINT32 at = 0; at < live->of->track_count; ++at)
				stop_track(live->tracks + at, live->of->tracks[at].count, TRUE);
		else
			stop_gently(self);
		break;
	case EVENT_PITCH:
	case EVENT_PITCH_AGAIN:
	case EVENT_VOLUME:
	case EVENT_VOLUME_AGAIN:
		mine->done = set_value(self, live->tracks + track_at, of, mine, since);
		break;
	case EVENT_MARKER:
	case EVENT_MARKER_AGAIN:
		tell_cue(self, NOTICE_MARKER, of->marker.marker);
		if (!mine->times_left) {
			mine->done = TRUE;
			break;
		}
		if (mine->times_left != XACT_NONE)
			--mine->times_left;
		mine->time += max(of->marker.every, 1);
		break;
	default:
		mine->done = TRUE;
		if (mine->wave)
			play_wave(mine->wave);
	}
}

/* ---- how it sounds ---- */

typedef struct moved {
	float volume, pitch, reverb, frequency, q;
} moved;

static void move_by_curves(const xact_cue *self, const codes *list, moved *by)
{
	const settings *const project = &self->bank->engine->settings;
	for (UINT32 number = 0; number < list->count; ++number)
		for (UINT32 at = 0; at < project->curve_count; ++at) {
			const curve *const its = project->curves + at;
			if (its->code != list->codes[number])
				continue;
			const float y = curve_at(its, value_of(self, its->variable));
			switch (its->parameter) {
			case CURVE_VOLUME:
				by->volume *= factor_of(y);
				break;
			case CURVE_PITCH:
				by->pitch += y;
				break;
			case CURVE_REVERB:
				by->reverb *= factor_of(y);
				break;
			case CURVE_FREQUENCY:
				by->frequency = y;
				break;
			case CURVE_Q:
				by->q = y;
			}
		}
}

static float fade_volume(const xact_cue *self)
{
	const live_sound *const live = self->sound;
	const UINT32 since = self->elapsed - live->fade_start;
	if (live->state == SOUND_FADES_IN)
		return since < live->fade_length ? (float)since / live->fade_length : 1;
	if (live->state == SOUND_FADES_OUT)
		return since < live->fade_length ? 1 - (float)since / live->fade_length : 0;
	return 1;
}

static void set_sounds(xact_cue *self)
{
	live_sound *const live = self->sound;
	const float outer = category_volume(&self->bank->engine->settings, live->of->category) * fade_volume(self);
	moved whole = {1, 0, 1, -1, -1};
	move_by_curves(self, &live->of->curves, &whole);
	live->loudness = 0;
	for (UINT32 at = 0; at < live->of->track_count; ++at) {
		const track *const its = live->of->tracks + at;
		moved by = whole;
		move_by_curves(self, &its->curves, &by);
		for (UINT32 number = 0; number < its->count; ++number) {
			const live_event *const mine = live->tracks[at].events + number;
			if (!mine->wave)
				continue;
			const float volume = mine->volume * live->tracks[at].volume * by.volume * outer;
			live->loudness = max(live->loudness, volume);
			set_wave_sound(mine->wave, volume, mine->pitch + live->tracks[at].pitch + by.pitch);
			if (its->filter != NO_FILTER)
				set_wave_filter(mine->wave, its->filter, by.frequency >= 0 ? by.frequency : mine->frequency, by.q >= 0 ? by.q : mine->q);
			if (live->of->presets.count)
				set_wave_reverb(mine->wave, by.reverb);
		}
	}
}

/* ---- the clock ---- */

/* Its waves go on and end; one whose loops differ begins again with another. TRUE while the track has something to play. */
static BOOL move_waves(xact_cue *self, live_sound *live, UINT32 track_at)
{
	const track *const its = live->of->tracks + track_at;
	BOOL busy = FALSE;
	for (UINT32 at = 0; at < its->count; ++at) {
		live_event *const mine = live->tracks[track_at].events + at;
		if (!mine->wave) {
			busy |= !mine->done;
			continue;
		}
		move_wave(mine->wave);
		if (mine->wave->state & XACT_STOPPED) {
			if (!mine->loops_left || !changes_on_loop(its->events + at))
				continue;
			destroy_wave(mine->wave);
			mine->wave = NULL;
			if (FAILED(draw_wave(self, live, track_at, at, TRUE, 0)))
				continue;
			if (mine->loops_left != XACT_FOREVER)
				--mine->loops_left;
			play_wave(mine->wave);
		}
		busy = TRUE;
	}
	return busy;
}

static BOOL all_ready(const xact_cue *self)
{
	const live_sound *const live = self->sound;
	for (UINT32 at = 0; live && at < live->of->track_count; ++at)
		for (UINT32 number = 0; number < live->of->tracks[at].count; ++number)
			if (live->tracks[at].events[number].wave && live->tracks[at].events[number].wave->state & XACT_PREPARING)
				return FALSE;
	return TRUE;
}

static void count_in_category(xact_cue *self)
{
	settings *const project = &self->bank->engine->settings;
	const UINT32 index = self->sound->of->category;
	if (index >= project->category_count || self->sound->category != XACT_NONE)
		return;
	self->sound->category = (WORD)index;
	++project->categories[index].instances;
}

/* The sound that was lingers beside the new one for as long as its maker meant it to. */
static void follow_variable(xact_cue *self)
{
	const WORD wanted = choice_for_value(self);
	if (wanted == XACT_NONE || wanted == self->chosen || (self->sound && self->sound->state >= SOUND_FADES_OUT))
		return;
	end_sound(self, &self->leaving);
	self->leaving = self->sound;
	self->sound = NULL;
	if (self->leaving)
		self->leaving->fade_start = self->elapsed;
	self->chosen = wanted;
	if (SUCCEEDED(make_sound(self, wanted)))
		count_in_category(self);
}

static void move_leaving(xact_cue *self)
{
	BOOL busy = FALSE;
	for (UINT32 at = 0; self->leaving && !self->leaving->over && at < self->leaving->of->track_count; ++at)
		busy |= move_waves(self, self->leaving, at);
	if (!busy || self->elapsed - self->leaving->fade_start >= self->data->choices[self->leaving->choice].linger)
		silence(self, self->leaving);
}

void clean_cue(xact_cue *self)
{
	if (self->state & XACT_STOPPED || !self->data->interactive)
		return;
	if (self->leaving && self->leaving->over)
		end_sound(self, &self->leaving);
	if (self->sound && self->sound->over)
		end_sound(self, &self->sound);
}

void move_cue(xact_cue *self)
{
	const UINT32 now = now_in_ms();
	if (self->state & XACT_STOPPED)
		return;
	if (self->state & XACT_PREPARING) {
		for (UINT32 at = 0; self->sound && at < self->sound->of->track_count; ++at)
			move_waves(self, self->sound, at);
		if (all_ready(self)) {
			self->state = (self->state & ~XACT_PREPARING) | XACT_PREPARED;
			tell_cue(self, NOTICE_CUE_PREPARED, 0);
		}
	}
	if (!(self->state & XACT_PLAYING) || self->state & XACT_PAUSED)
		return;
	self->elapsed += now - self->last;
	self->last = now;
	if (self->data->interactive)
		follow_variable(self);
	move_leaving(self);
	live_sound *const live = self->sound;
	if (!live || live->over)
		return;
	if (live->state == SOUND_FADES_IN && self->elapsed - live->fade_start >= live->fade_length)
		live->state = SOUND_PLAYS;
	if (live->state >= SOUND_FADES_OUT && self->elapsed - live->fade_start >= live->fade_length) {
		finish_cue(self);
		return;
	}
	/* A sound that waits for another to leave has not begun. */
	if ((INT32)(self->elapsed - live->begun) < 0)
		return;
	BOOL busy = FALSE;
	for (UINT32 at = 0; at < live->of->track_count; ++at)
		for (UINT32 number = 0; number < live->of->tracks[at].count; ++number) {
			const UINT32 since = self->elapsed - live->begun;
			live_event *const mine = live->tracks[at].events + number;
			/* A cue that was held up catches up with what it should have repeated, but not forever. */
			for (int again = 0; again < 64 && !mine->done && since >= mine->time; ++again)
				run_event(self, at, number, since);
		}
	for (UINT32 at = 0; at < live->of->track_count; ++at)
		busy |= move_waves(self, live, at);
	if (!busy) {
		/* An interactive one waits for its variable to choose another sound. */
		if (self->data->interactive && !(self->state & XACT_STOPPING))
			silence(self, live);
		else
			finish_cue(self);
		return;
	}
	set_sounds(self);
}

/* ---- too many ---- */

/* Which of the cues that play gives way: of the same cue, or of the same category. */
static xact_cue *to_replace(const xact_cue *self, UINT32 behaviour, UINT32 of_category)
{
	xact_cue *found = NULL;
	for (const xact_sound_bank *bank = self->bank->engine->sound_banks; bank; bank = bank->next)
		for (xact_cue *each = bank->playing; each; each = each->next) {
			if (each == self || !each->sound || !(each->state & XACT_PLAYING) || each->sound->state >= SOUND_FADES_OUT ||
				(of_category == XACT_NONE ? each->data != self->data : each->sound->of->category != of_category))
				continue;
			if (!found || (behaviour == LIMIT_REPLACES_QUIETEST ? each->sound->loudness < found->sound->loudness :
				behaviour == LIMIT_REPLACES_LOWEST ? each->sound->of->priority < found->sound->of->priority : each->elapsed > found->elapsed))
				found = each;
		}
	return found;
}

static BOOL make_way(xact_cue *self, UINT32 behaviour, UINT32 of_category, UINT32 fade_in, UINT32 fade_out)
{
	if (behaviour == LIMIT_FAILS)
		return FALSE;
	xact_cue *const gone = to_replace(self, behaviour, of_category);
	if (!gone)
		return TRUE;
	if (fade_out) {
		gone->state |= XACT_STOPPING;
		fade(gone, SOUND_FADES_OUT, fade_out);
	} else
		finish_cue(gone);
	if (self->sound && fade_in)
		fade(self, SOUND_FADES_IN, fade_in);
	/* One that queues begins when the other is gone. */
	if (self->sound && behaviour == LIMIT_QUEUES)
		self->sound->begun = self->sound->fade_start = self->elapsed + fade_out;
	return TRUE;
}

/* ---- what the engine and the program do with a cue ---- */

HRESULT play_cue(xact_cue *self)
{
	cue_data *const data = self->data;
	const settings *const project = &self->bank->engine->settings;
	if (self->state & (XACT_PLAYING | XACT_STOPPING | XACT_STOPPED))
		return XACT_INVALID_USAGE;
	const category *const its = self->sound && self->sound->of->category < project->category_count ? project->categories + self->sound->of->category : NULL;
	if ((data->limit != XACT_FOREVER && data->instances >= data->limit && !make_way(self, data->behaviour, XACT_NONE, data->fade_in, data->fade_out)) ||
		(its && its->limit != XACT_FOREVER && its->instances >= its->limit && !make_way(self, its->behaviour, self->sound->of->category, its->fade_in, its->fade_out))) {
		finish_cue(self);
		return XACT_INSTANCE_LIMIT;
	}
	self->state = (self->state & ~XACT_PREPARED) | XACT_PLAYING;
	self->last = now_in_ms();
	self->counted = TRUE;
	++data->instances;
	if (self->sound)
		count_in_category(self);
	tell_instances(self, FALSE);
	tell_cue(self, NOTICE_CUE_PLAY, 0);
	move_cue(self);
	return S_OK;
}

void stop_cue(xact_cue *self, BOOL at_once)
{
	if (self->state & XACT_STOPPED)
		return;
	if (at_once || !self->sound || self->sound->over || !(self->state & XACT_PLAYING) || self->state & XACT_PAUSED)
		finish_cue(self);
	else
		stop_gently(self);
}

void pause_cue(xact_cue *self, BOOL pause)
{
	live_sound *const live = self->sound;
	if (self->state & XACT_STOPPED || !(self->state & XACT_PAUSED) == !pause)
		return;
	if (pause)
		move_cue(self);
	if (self->state & XACT_STOPPED)
		return;
	self->state ^= XACT_PAUSED;
	self->last = now_in_ms();
	for (UINT32 at = 0; live && at < live->of->track_count; ++at)
		for (UINT32 number = 0; number < live->of->tracks[at].count; ++number)
			if (live->tracks[at].events[number].wave)
				pause_wave(live->tracks[at].events[number].wave, pause);
}

/* One that still plays ends here, and tells of its end after that of its waves. */
void destroy_cue(xact_cue *gone)
{
	xact_cue **at = &gone->bank->playing;
	const BOOL sounds = gone->sound || gone->leaving, plays = gone->counted;
	if (plays) {
		gone->counted = FALSE;
		--gone->data->instances;
		tell_instances(gone, FALSE);
	}
	end_sound(gone, &gone->leaving);
	end_sound(gone, &gone->sound);
	gone->state = XACT_STOPPED;
	if (plays && sounds)
		tell_cue(gone, NOTICE_CUE_STOP, 0);
	tell(gone->bank->engine, &(xact_notice){.type = NOTICE_CUE_DESTROYED, .cue = {gone->index, &gone->bank->face, &gone->face}});
	while (*at && *at != gone)
		at = &(*at)->next;
	if (*at)
		*at = gone->next;
	HeapFree(GetProcessHeap(), 0, gone->variables);
	HeapFree(GetProcessHeap(), 0, gone->matrix);
	HeapFree(GetProcessHeap(), 0, gone->sends);
	HeapFree(GetProcessHeap(), 0, gone);
}

HRESULT make_cue(xact_sound_bank *bank, UINT32 index, UINT32 flags, LONG offset, xact_cue **out)
{
	xact_engine *const engine = bank->engine;
	const settings *const project = &engine->settings;
	HRESULT status = S_OK;
	(void)flags;
	if (index >= bank->cue_count)
		return XACT_INVALID_CUE;
	xact_cue *const made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made);
	if (!made || !(made->variables = HeapAlloc(GetProcessHeap(), 0, (project->variable_count + 1) * sizeof *made->variables))) {
		HeapFree(GetProcessHeap(), 0, made);
		return E_OUTOFMEMORY;
	}
	made->face.calls = calls_of_cue(engine->is_second);
	made->bank = bank;
	made->index = (WORD)index;
	made->data = bank->cues + index;
	made->elapsed = max(offset, 0);
	made->state = XACT_PREPARING;
	made->chosen = XACT_NONE;
	for (UINT32 at = 0; at < project->variable_count; ++at)
		made->variables[at] = project->variables[at].initial;
	if (!made->data->interactive) {
		cue_data *const data = made->data;
		data->last = data->count > 1 ? pick(engine, data->order, data->count, data->last, &data->choices->odds, sizeof(cue_choice)) : 0;
		status = make_sound(made, data->last);
	}
	if (FAILED(status)) {
		tell_cue(made, NOTICE_CUE_DESTROYED, 0);
		HeapFree(GetProcessHeap(), 0, made->variables);
		HeapFree(GetProcessHeap(), 0, made);
		return status;
	}
	made->next = bank->playing;
	bank->playing = made;
	*out = made;
	move_cue(made);
	return S_OK;
}

/* ---- the calls of a cue ---- */

#define BEGIN xact_cue *const self = cue_of(face); xact_engine *const engine = self->bank->engine; EnterCriticalSection(&engine->lock)
#define END LeaveCriticalSection(&engine->lock)

static HRESULT WINAPI cue_play(xact_cue_face *face)
{
	BEGIN;
	const HRESULT status = play_cue(self);
	END;
	return status;
}

static HRESULT WINAPI cue_stop(xact_cue_face *face, DWORD flags)
{
	BEGIN;
	stop_cue(self, flags & XACT_STOP_IMMEDIATE);
	END;
	return S_OK;
}

static HRESULT WINAPI cue_state(xact_cue_face *face, DWORD *out)
{
	if (!out)
		return E_INVALIDARG;
	BEGIN;
	*out = self->state;
	END;
	return S_OK;
}

static HRESULT WINAPI cue_destroy(xact_cue_face *face)
{
	BEGIN;
	destroy_cue(self);
	END;
	return S_OK;
}

static HRESULT WINAPI cue_matrix(xact_cue_face *face, UINT32 from, UINT32 to, const float *matrix)
{
	if (!matrix)
		return E_INVALIDARG;
	if (!from || from > 8)
		return E_FAIL;
	BEGIN;
	HRESULT status = to == engine->mastering->channels ? S_OK : E_INVALIDARG;
	float *const copy = SUCCEEDED(status) ? HeapAlloc(GetProcessHeap(), 0, from * to * sizeof *copy) : NULL;
	if (SUCCEEDED(status) && !copy)
		status = E_OUTOFMEMORY;
	if (copy) {
		memcpy(copy, matrix, from * to * sizeof *copy);
		HeapFree(GetProcessHeap(), 0, self->matrix);
		self->matrix = copy;
		self->matrix_from = from;
		self->matrix_to = to;
		for (xact_wave *each = engine->waves; each; each = each->next)
			if (each->cue == self)
				set_wave_matrix(each, from, to, copy);
	}
	END;
	return status;
}

static WORD WINAPI cue_variable_index(xact_cue_face *face, const char *name)
{
	const settings *const project = &cue_of(face)->bank->engine->settings;
	for (UINT32 at = 0; name && at < project->variable_count; ++at)
		if (project->variables[at].flags & VARIABLE_PUBLIC && project->variables[at].flags & VARIABLE_OF_CUE && named(project->variables + at, name))
			return (WORD)at;
	return XACT_NONE;
}

static BOOL has_variable(const xact_engine *engine, UINT32 index, BOOL writes)
{
	const settings *const project = &engine->settings;
	if (index >= project->variable_count)
		return FALSE;
	const UINT32 flags = project->variables[index].flags;
	return flags & VARIABLE_PUBLIC && flags & VARIABLE_OF_CUE && !(writes && flags & VARIABLE_READ_ONLY);
}

static HRESULT WINAPI cue_set_variable(xact_cue_face *face, WORD index, float value)
{
	BEGIN;
	const BOOL right = has_variable(engine, index, TRUE);
	if (right) {
		const variable *const of = engine->settings.variables + index;
		self->variables[index] = max(of->low, min(of->high, value));
		tell(engine, &(xact_notice){.type = NOTICE_LOCAL_VARIABLE, .variable = {self->index, &self->bank->face, &self->face, index, self->variables[index], TRUE}});
	}
	END;
	return right ? S_OK : XACT_INVALID_VARIABLE;
}

static HRESULT WINAPI cue_get_variable(xact_cue_face *face, WORD index, float *out)
{
	if (!out)
		return E_INVALIDARG;
	BEGIN;
	const BOOL right = has_variable(engine, index, FALSE);
	if (right)
		*out = value_of(self, index);
	END;
	return right ? S_OK : XACT_INVALID_VARIABLE;
}

static HRESULT WINAPI cue_pause(xact_cue_face *face, BOOL pause)
{
	BEGIN;
	pause_cue(self, pause);
	END;
	return S_OK;
}

static void tell_properties(const cue_data *of, xact_cue_properties *out)
{
	lstrcpynA(out->name, of->name ? of->name : "", sizeof out->name);
	out->interactive = of->interactive;
	out->variable = of->variable;
	out->variations = of->count;
	out->limit = of->limit;
	out->instances = of->instances;
}

/* What of a track the program is told is that of the first wave it plays, but the longest of them all. */
static void tell_track(const live_sound *live, UINT32 track_at, xact_track_properties *out)
{
	const track *const its = live->of->tracks + track_at;
	BOOL told = FALSE;
	for (UINT32 at = 0; at < its->count; ++at) {
		const event *const of = its->events + at;
		const live_event *const mine = live->tracks[track_at].events + at;
		if (!is_wave(of))
			continue;
		if (mine->wave) {
			const xact_entry *const entry = &mine->wave->source.entry;
			const LONG length = of->wave.loops == XACT_FOREVER ? MAXLONG : (LONG)((UINT64)wave_length(entry) * SECOND / FORMAT_RATE(entry->format)) * (of->wave.loops + 1);
			out->duration = max(out->duration, length);
			if (!out->channels)
				out->channels = FORMAT_CHANNELS(entry->format);
		}
		if (told)
			continue;
		told = TRUE;
		out->variations = of->wave.count;
		out->variation = mine->choice;
		out->loops = of->wave.loops;
	}
}

static HRESULT WINAPI cue_properties(xact_cue_face *face, xact_cue_instance_properties **out)
{
	if (!out)
		return E_INVALIDARG;
	BEGIN;
	/* An interactive one tells of the sound that is leaving as long as there is one. */
	const live_sound *const live = self->state & XACT_STOPPED ? NULL : self->leaving ? self->leaving : self->sound;
	const UINT32 tracks = live ? live->of->track_count : 0;
	const SIZE_T size = sizeof **out + (tracks ? tracks - 1 : 0) * sizeof *(*out)->sound.tracks;
	xact_cue_instance_properties *const made = *out = CoTaskMemAlloc(size);
	if (made) {
		memset(made, 0, size);
		made->attributes = 1;
		tell_properties(self->data, &made->cue);
		made->variation.index = made->sound.category = XACT_NONE;
		made->sound.pitch = OCTAVE_BELOW;
		if (live) {
			const cue_choice *const chosen = self->data->choices + live->choice;
			made->variation.index = live->choice;
			made->variation.weight = chosen->odds.weight;
			made->variation.low = chosen->low;
			made->variation.high = chosen->high;
			made->variation.linger = chosen->linger;
			made->sound.category = live->of->category;
			made->sound.priority = live->of->priority;
			made->sound.pitch = live->of->pitch;
			made->sound.volume = live->of->volume;
			made->sound.count = (WORD)tracks;
			for (UINT32 at = 0; at < tracks; ++at)
				tell_track(live, at, made->sound.tracks + at);
		}
	}
	END;
	return made ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI cue_outputs(xact_cue_face *face, const void *sends)
{
	const XAUDIO2_VOICE_SENDS *const given = sends;
	const SIZE_T list = given ? given->SendCount * sizeof *given->pSends : 0;
	XAUDIO2_VOICE_SENDS *copy = NULL;
	if (given) {
		if (!(copy = HeapAlloc(GetProcessHeap(), 0, sizeof *copy + list)))
			return E_OUTOFMEMORY;
		copy->SendCount = given->SendCount;
		copy->pSends = (void *)(copy + 1);
		memcpy(copy->pSends, given->pSends, list);
	}
	BEGIN;
	HRESULT status = S_OK;
	for (xact_wave *each = engine->waves; each; each = each->next)
		if (each->cue == self && SUCCEEDED(status))
			status = source_voice_vtbl.SetOutputVoices(each->voice, copy);
	HeapFree(GetProcessHeap(), 0, self->sends);
	self->sends = copy;
	END;
	return status;
}

static HRESULT WINAPI cue_output_matrix(xact_cue_face *face, void *voice, UINT32 from, UINT32 to, const float *matrix)
{
	BEGIN;
	HRESULT status = S_OK;
	for (xact_wave *each = engine->waves; each; each = each->next)
		if (each->cue == self && SUCCEEDED(status))
			status = source_voice_vtbl.SetOutputMatrix(each->voice, voice, from, to, matrix, XAUDIO2_COMMIT_NOW);
	END;
	return status;
}

/* The second version could also send each channel of a cue where the program liked, which nothing did. */
static HRESULT WINAPI cue_get_map(xact_cue_face *face, void *map, DWORD size, DWORD *needed) { return E_NOTIMPL; }
static HRESULT WINAPI cue_set_map(xact_cue_face *face, void *map) { return E_NOTIMPL; }
static HRESULT WINAPI cue_get_volumes(xact_cue_face *face, void *volumes) { return E_NOTIMPL; }
static HRESULT WINAPI cue_set_volumes(xact_cue_face *face, void *volumes) { return E_NOTIMPL; }

static const struct xact_cue_face_calls cue_calls = {cue_play, cue_stop, cue_state, cue_destroy, cue_matrix, cue_variable_index, cue_set_variable, cue_get_variable, cue_pause, cue_properties, cue_outputs,
	cue_output_matrix};
static const void *const second_cue_calls[] = {cue_play, cue_stop, cue_state, cue_destroy, cue_get_map, cue_set_map, cue_get_volumes, cue_set_volumes, cue_matrix, cue_variable_index, cue_set_variable,
	cue_get_variable, cue_pause, cue_properties};
const void *calls_of_cue(BOOL second) { return second ? (const void *)second_cue_calls : &cue_calls; }

/* ---- the calls of a sound bank ---- */

static WORD WINAPI sounds_index(xact_sound_bank_face *face, const char *name)
{
	const xact_sound_bank *const self = sounds_of(face);
	for (UINT32 at = 0; name && at < self->cue_count; ++at)
		if (self->cues[at].name && !strcmp(self->cues[at].name, name))
			return (WORD)at;
	return XACT_NONE;
}

static HRESULT WINAPI sounds_count(xact_sound_bank_face *face, WORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = sounds_of(face)->cue_count;
	return S_OK;
}

static HRESULT WINAPI sounds_properties(xact_sound_bank_face *face, WORD index, xact_cue_properties *out)
{
	xact_sound_bank *const self = sounds_of(face);
	if (!out)
		return E_INVALIDARG;
	if (index >= self->cue_count)
		return XACT_INVALID_CUE;
	EnterCriticalSection(&self->engine->lock);
	tell_properties(self->cues + index, out);
	LeaveCriticalSection(&self->engine->lock);
	return S_OK;
}

static HRESULT WINAPI sounds_prepare(xact_sound_bank_face *face, WORD index, DWORD flags, LONG offset, xact_cue_face **out)
{
	xact_sound_bank *const self = sounds_of(face);
	xact_cue *made;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	EnterCriticalSection(&self->engine->lock);
	const HRESULT status = make_cue(self, index, flags, offset, &made);
	if (SUCCEEDED(status))
		*out = &made->face;
	LeaveCriticalSection(&self->engine->lock);
	return status;
}

/* A cue the program does not ask for goes when it has played. */
static HRESULT WINAPI sounds_play(xact_sound_bank_face *face, WORD index, DWORD flags, LONG offset, xact_cue_face **out)
{
	xact_sound_bank *const self = sounds_of(face);
	xact_cue *made;
	if (out)
		*out = NULL;
	EnterCriticalSection(&self->engine->lock);
	HRESULT status = make_cue(self, index, flags, offset, &made);
	if (SUCCEEDED(status)) {
		made->unowned = !out;
		if (FAILED(status = play_cue(made)))
			destroy_cue(made);
		else if (out)
			*out = &made->face;
	}
	LeaveCriticalSection(&self->engine->lock);
	return status;
}

static HRESULT WINAPI sounds_stop(xact_sound_bank_face *face, WORD index, DWORD flags)
{
	xact_sound_bank *const self = sounds_of(face);
	if (index >= self->cue_count)
		return E_INVALIDARG;
	EnterCriticalSection(&self->engine->lock);
	for (xact_cue *each = self->playing; each; each = each->next)
		if (each->index == index)
			stop_cue(each, flags & XACT_STOP_IMMEDIATE);
	LeaveCriticalSection(&self->engine->lock);
	return S_OK;
}

static HRESULT WINAPI sounds_destroy(xact_sound_bank_face *face)
{
	xact_sound_bank *const self = sounds_of(face);
	xact_engine *const engine = self->engine;
	EnterCriticalSection(&engine->lock);
	destroy_sound_bank(self);
	LeaveCriticalSection(&engine->lock);
	return S_OK;
}

static HRESULT WINAPI sounds_state(xact_sound_bank_face *face, DWORD *out)
{
	xact_sound_bank *const self = sounds_of(face);
	if (!out)
		return E_INVALIDARG;
	EnterCriticalSection(&self->engine->lock);
	*out = self->playing ? XACT_IN_USE : 0;
	LeaveCriticalSection(&self->engine->lock);
	return S_OK;
}

static const struct xact_sound_bank_face_calls sound_calls = {sounds_index, sounds_count, sounds_properties, sounds_prepare, sounds_play, sounds_stop, sounds_destroy, sounds_state};
static const void *const first_sound_calls[] = {sounds_index, sounds_prepare, sounds_play, sounds_stop, sounds_destroy, sounds_state};
const void *calls_of_sound_bank(BOOL first) { return first ? (const void *)first_sound_calls : &sound_calls; }

HRESULT make_sound_bank(xact_engine *engine, const void *data, UINT32 size, UINT32 flags, xact_sound_bank_face **out)
{
	xact_sound_bank *const made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	made->face.calls = calls_of_sound_bank(engine->is_first);
	made->engine = engine;
	const HRESULT status = read_sound_bank(made, data, size);
	if (FAILED(status)) {
		arena_free(&made->memory);
		HeapFree(GetProcessHeap(), 0, made);
		return status;
	}
	made->managed = flags & XACT_MANAGE_DATA ? (void *)data : NULL;
	made->next = engine->sound_banks;
	engine->sound_banks = made;
	*out = &made->face;
	return S_OK;
}

void destroy_sound_bank(xact_sound_bank *gone)
{
	xact_engine *const engine = gone->engine;
	xact_sound_bank **at = &engine->sound_banks;
	while (gone->playing)
		destroy_cue(gone->playing);
	tell(engine, &(xact_notice){.type = NOTICE_SOUND_BANK_DESTROYED, .sound_bank = &gone->face});
	while (*at && *at != gone)
		at = &(*at)->next;
	if (*at)
		*at = gone->next;
	CoTaskMemFree(gone->managed);
	arena_free(&gone->memory);
	HeapFree(GetProcessHeap(), 0, gone);
}
