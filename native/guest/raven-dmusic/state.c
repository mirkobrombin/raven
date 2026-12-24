/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: a segment while it plays. */
#include "play.h"

static state *of_state(IDirectMusicSegmentState8 *self) { return (state *)self; }

static HRESULT WINAPI state_repeats(IDirectMusicSegmentState8 *self, DWORD *out) { return out ? (*out = of_state(self)->left, S_OK) : E_POINTER; }

static HRESULT WINAPI state_segment(IDirectMusicSegmentState8 *self, IDirectMusicSegment **out)
{
	if (!out)
		return E_POINTER;
	thing_reference(&of_state(self)->segment->thing);
	*out = (IDirectMusicSegment *)of_state(self)->segment;
	return S_OK;
}

static HRESULT WINAPI state_start(IDirectMusicSegmentState8 *self, MUSIC_TIME *out) { return out ? (*out = of_state(self)->start, S_OK) : E_POINTER; }
static HRESULT WINAPI state_seek(IDirectMusicSegmentState8 *self, MUSIC_TIME *out) { return out ? (*out = of_state(self)->next, S_OK) : E_POINTER; }
static HRESULT WINAPI state_point(IDirectMusicSegmentState8 *self, MUSIC_TIME *out) { return out ? (*out = of_state(self)->seek, S_OK) : E_POINTER; }

static HRESULT WINAPI state_config(IDirectMusicSegmentState8 *self, REFGUID type, DWORD group, DWORD index, DWORD on, DWORD off)
{
	state *const mine = of_state(self);
	DWORD at;
	BOOL found = FALSE;
	if (!type)
		return E_POINTER;
	for (at = 0; at < mine->count; ++at) {
		IPersistStream *persist;
		CLSID identity;
		DWORD in = 0;
		if (!same(type, &GUID_DirectMusicAllTypes)) {
			if (FAILED(IDirectMusicTrack_QueryInterface(mine->tracks[at].track, &IID_IPersistStream, (void **)&persist)))
				continue;
			IPersistStream_GetClassID(persist, &identity);
			IPersistStream_Release(persist);
			if (!same(type, &identity))
				continue;
		}
		IDirectMusicSegment_GetTrackGroup((IDirectMusicSegment *)mine->segment, mine->tracks[at].track, &in);
		if (!(in & group) || (index != DMUS_SEG_ALLTRACKS && index--))
			continue;
		mine->tracks[at].flags = (mine->tracks[at].flags | on) & ~off;
		found = TRUE;
		if (index != DMUS_SEG_ALLTRACKS)
			break;
	}
	return found ? S_OK : DMUS_E_TRACK_NOT_FOUND;
}

static HRESULT WINAPI state_object(IDirectMusicSegmentState8 *self, DWORD channel, DWORD stage, DWORD buffer, REFGUID object, DWORD index, REFGUID iid,
	void **out)
{
	state *const mine = of_state(self);
	return mine->performance ? object_in_path(mine->performance, mine, mine->path, channel, stage, buffer, object, index, iid, out) : DMUS_E_NOT_FOUND;
}

static IDirectMusicSegmentState8Vtbl state_table = {IDENTITY(IDirectMusicSegmentState8), state_repeats, state_segment, state_start, state_seek, state_point,
	state_config, state_object};

static void destroy_state(thing *self)
{
	state *const mine = (state *)self;
	close_state(mine);
	if (mine->after)
		thing_release(&mine->after->thing);
	if (mine->path)
		thing_release(&mine->path->thing);
	thing_release(&mine->segment->thing);
}

static const IID *const state_faces[] = {&IID_IDirectMusicSegmentState, &IID_IDirectMusicSegmentState8, NULL};
static const kind state_kind = {.faces = state_faces, .destroy = destroy_state};

state *state_of(IUnknown *face)
{
	IDirectMusicSegmentState *found;
	state *mine;
	if (!face || FAILED(IUnknown_QueryInterface(face, &IID_IDirectMusicSegmentState, (void **)&found)))
		return NULL;
	mine = known(found, &state_kind);
	IDirectMusicSegmentState_Release(found);
	return mine;
}

state *state_of_track(performance *self, DWORD track)
{
	DWORD index;
	for (index = 0; track && index < self->state_count; ++index)
		if (self->states[index]->count && track - self->states[index]->tracks[0].id < self->states[index]->count)
			return self->states[index];
	return NULL;
}

HRESULT new_state(performance *self, segment *segment, path *path, state **out)
{
	state *const made = new_thing(sizeof *made, &state_kind, &state_table);
	DWORD index;
	if (!(*out = made))
		return E_OUTOFMEMORY;
	made->performance = self;
	made->segment = segment;
	thing_reference(&segment->thing);
	if ((made->path = path))
		thing_reference(&path->thing);
	made->end = FOREVER;
	made->left = segment->repeats;
	made->seek = made->next = segment->start;
	if (!(made->tracks = LocalAlloc(LPTR, (segment->count + 1) * sizeof *made->tracks))) {
		thing_release(&made->thing);
		return E_OUTOFMEMORY;
	}
	for (index = 0; index < segment->count; ++index) {
		track_state *const track = &made->tracks[index];
		track->track = segment->tracks[index].track;
		track->flags = segment->tracks[index].flags;
		track->id = self->next_track++;
		IDirectMusicTrack_AddRef(track->track);
		++made->count;
	}
	return S_OK;
}

/* The time from the beginning of a segment that is as long as its wave. */
static REFERENCE_TIME time_in(const segment *segment, MUSIC_TIME at) { return at * segment->lasts / max(segment->length, 1); }

/* The time of the performance at a place of the repetition that is made now. */
static MUSIC_TIME moment_of(const state *self, MUSIC_TIME at)
{
	return self->segment->lasts ? to_music(self->performance, self->clock + time_in(self->segment, at)) : self->offset + at;
}

/* The place that is played at a time of the performance. */
static MUSIC_TIME place_of(const state *self, MUSIC_TIME time)
{
	return self->segment->lasts ? (MUSIC_TIME)((to_reference(self->performance, time) - self->clock) * self->segment->length / self->segment->lasts) :
		time - self->offset;
}

/* The tracks prepare themselves only once the state is known to the performance. */
static void begin_state(state *self)
{
	DWORD index;
	const DWORD flags = self->control ? DMUS_SEGF_CONTROL : self->primary ? 0 : DMUS_SEGF_SECONDARY;
	self->begun = TRUE;
	self->offset = self->start - self->seek;
	self->clock = to_reference(self->performance, self->start);
	if (self->segment->lasts)
		self->clock -= time_in(self->segment, self->seek);
	for (index = 0; index < self->count; ++index)
		IDirectMusicTrack_InitPlay(self->tracks[index].track, (IDirectMusicSegmentState *)self, face_of(self->performance), &self->tracks[index].data,
			self->tracks[index].id, flags);
	if (self->primary && !self->performance->sounding) {
		self->performance->sounding = TRUE;
		notify(self->performance, self, &GUID_NOTIFICATION_PERFORMANCE, DMUS_NOTIFICATION_MUSICSTARTED, self->start, 0, 0);
	}
	notify(self->performance, self, &GUID_NOTIFICATION_SEGMENT, DMUS_NOTIFICATION_SEGSTART, self->start, 0, 0);
}

void close_state(state *self)
{
	while (self->count) {
		track_state *const track = &self->tracks[--self->count];
		if (self->begun)
			IDirectMusicTrack_EndPlay(track->track, track->data);
		IDirectMusicTrack_Release(track->track);
	}
	LocalFree(self->tracks);
	self->tracks = NULL;
}

/* A track that changes how the others are heard goes first. */
static int rank_of(IDirectMusicTrack *track) { return IDirectMusicTrack_IsParamSupported(track, &GUID_TempoParam) == S_OK ? 0 : 1; }

static void play_tracks(state *self, MUSIC_TIME from, MUSIC_TIME to, DWORD flags)
{
	int rank;
	DWORD index;
	for (rank = 0; rank < 2; ++rank)
		for (index = 0; index < self->count; ++index) {
			track_state *const track = &self->tracks[index];
			DWORD more = flags;
			if (rank_of(track->track) != rank)
				continue;
			if (!(track->flags & DMUS_TRACKCONFIG_PLAY_ENABLED))
				more |= DMUS_TRACKF_PLAY_OFF;
			if (!(track->flags & DMUS_TRACKCONFIG_NOTIFICATION_ENABLED))
				more |= DMUS_TRACKF_NOTIFY_OFF;
			IDirectMusicTrack_Play(track->track, track->data, from, to, self->offset, more, face_of(self->performance), (IDirectMusicSegmentState *)self,
				track->id);
		}
}

/* Tells of the beats of a part of the segment, which the time signature of the segment gives. */
static void tell_beats(state *self, MUSIC_TIME from, MUSIC_TIME to)
{
	performance *const from_all = self->performance;
	DMUS_TIMESIGNATURE signature = {0, 4, 4, 4};
	MUSIC_TIME beat, at;
	if (!self->primary || (!has_type(from_all->types, from_all->type_count, &GUID_NOTIFICATION_MEASUREANDBEAT) &&
		!has_type(self->segment->types, self->segment->type_count, &GUID_NOTIFICATION_MEASUREANDBEAT)))
		return;
	for (at = from; at < to; at += beat) {
		MUSIC_TIME next = 0, base;
		if (FAILED(segment_param(self->segment, &GUID_TimeSignature, ~0u, 0, at, &next, &signature)))
			signature.mtTime = -at;
		base = at + signature.mtTime;
		beat = beat_of(&signature);
		/* The first beat at or after the place. */
		at = base + (at - base + beat - 1) / beat * beat;
		if (at < to)
			notify(from_all, self, &GUID_NOTIFICATION_MEASUREANDBEAT, DMUS_NOTIFICATION_MEASUREBEAT, self->offset + at,
				(DWORD)((at - base) / beat) % signature.bBeatsPerMeasure, (DWORD)((at - base) / measure_of(&signature)));
	}
}

static void finish_state(state *self, MUSIC_TIME time)
{
	self->over = TRUE;
	self->end = time;
}

void advance_state(state *self, MUSIC_TIME until)
{
	DWORD flags = self->dirty ? DMUS_TRACKF_DIRTY : 0;
	segment *const segment = self->segment;
	if (self->over)
		return;
	if (self->after) {
		if (!self->after->over)
			return;
		self->start = max(self->after->end, self->start);
		thing_release(&self->after->thing);
		self->after = NULL;
	}
	if (self->start >= until)
		return;
	if (!self->begun) {
		begin_state(self);
		flags = DMUS_TRACKF_START | DMUS_TRACKF_SEEK;
	}
	self->dirty = FALSE;
	for (;;) {
		const MUSIC_TIME loop_end = segment->loop_end && segment->loop_end <= segment->length ? segment->loop_end : segment->length;
		const BOOL again = self->left && loop_end > segment->loop_start && self->next < loop_end;
		const MUSIC_TIME stop = again ? loop_end : segment->length;
		const MUSIC_TIME to = min(stop, place_of(self, until));
		if (to > self->next) {
			play_tracks(self, self->next, to, flags);
			tell_beats(self, self->next, to);
			self->next = to;
			flags = 0;
		}
		if (self->next < stop)
			break;
		if (!again) {
			const MUSIC_TIME end = moment_of(self, segment->length);
			finish_state(self, end);
			notify(self->performance, self, &GUID_NOTIFICATION_SEGMENT, DMUS_NOTIFICATION_SEGALMOSTEND, max(end - DMUS_PPQ, self->start), 0, 0);
			notify(self->performance, self, &GUID_NOTIFICATION_SEGMENT, DMUS_NOTIFICATION_SEGEND, end, 0, 0);
			break;
		}
		if (self->left != DMUS_SEG_REPEAT_INFINITE)
			--self->left;
		++self->repeated;
		if (segment->lasts) {
			/* A wave is repeated by the clock, not by the rounded ticks. */
			self->clock += time_in(segment, loop_end - segment->loop_start);
			self->offset = to_music(self->performance, self->clock);
		} else {
			self->offset += loop_end - segment->loop_start;
		}
		self->next = segment->loop_start;
		flags = DMUS_TRACKF_LOOP | DMUS_TRACKF_SEEK;
		notify(self->performance, self, &GUID_NOTIFICATION_SEGMENT, DMUS_NOTIFICATION_SEGLOOP, moment_of(self, self->next), 0, 0);
	}
}

void end_state(state *self, MUSIC_TIME time)
{
	const BOOL playing = !self->over || self->end > time;
	const REFERENCE_TIME when = to_reference(self->performance, time);
	DWORD index;
	if (!playing)
		return;
	flush_state(self->performance, self, time);
	for (index = 0; index < self->performance->block_count; ++index) {
		DWORD track;
		if (self->performance->blocks[index].routes[0].engine)
			for (track = 0; track < self->count; ++track)
				if (IDirectMusicTrack_IsParamSupported(self->tracks[track].track, &CLSID_DirectMusicWaveTrack) == S_OK)
					engine_stop_wave(self->performance->blocks[index].routes[0].engine, when, self->tracks[track].id | 0x80000000);
	}
	finish_state(self, time);
	if (self->begun)
		notify(self->performance, self, &GUID_NOTIFICATION_SEGMENT, DMUS_NOTIFICATION_SEGABORT, time, 0, 0);
}
