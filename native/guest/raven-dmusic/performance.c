/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: the performance, which plays segments on audio paths. */
#include "play.h"

static performance *of_performance(IDirectMusicPerformance8 *self) { return (performance *)self; }
IDirectMusicPerformance *face_of(performance *self) { return (IDirectMusicPerformance *)self; }

/* ---- routes ---- */

route *route_of(performance *self, DWORD channel)
{
	DWORD index;
	for (index = 0; index < self->block_count; ++index)
		if (self->blocks[index].number == channel / 16)
			return &self->blocks[index].routes[channel % 16];
	return NULL;
}

static BOOL set_route(performance *self, DWORD channel, IDirectMusicPort *port, DWORD group, DWORD number)
{
	route *to = route_of(self, channel);
	if (!to) {
		route_block *const grown = self->blocks ?
			LocalReAlloc(self->blocks, (self->block_count + 1) * sizeof *grown, LMEM_MOVEABLE | LMEM_ZEROINIT) : LocalAlloc(LPTR, sizeof *grown);
		if (!grown)
			return FALSE;
		self->blocks = grown;
		memset(&grown[self->block_count], 0, sizeof *grown);
		grown[self->block_count++].number = channel / 16;
		to = route_of(self, channel);
	}
	to->port = port;
	to->engine = engine_of(port);
	to->group = group;
	to->number = number;
	return TRUE;
}

BOOL add_block(performance *self, DWORD number, IDirectMusicPort *port, DWORD group)
{
	DWORD index;
	for (index = 0; index < 16; ++index)
		if (!set_route(self, number * 16 + index, port, group, index))
			return FALSE;
	return TRUE;
}

void remove_routes(performance *self, IDirectMusicPort *port)
{
	DWORD block, index;
	for (block = 0; block < self->block_count; ++block) {
		BOOL used = FALSE;
		for (index = 0; index < 16; ++index) {
			route *const to = &self->blocks[block].routes[index];
			if (to->port == port)
				memset(to, 0, sizeof *to);
			used |= to->port != NULL;
		}
		if (!used)
			self->blocks[block--] = self->blocks[--self->block_count];
	}
}

void apply_volumes(performance *self, float seconds)
{
	DWORD index;
	for (index = 0; index < self->block_count; ++index)
		if (self->blocks[index].routes[0].engine)
			engine_volume(self->blocks[index].routes[0].engine, power_of_two((float)(self->master_volume + self->blocks[index].volume) / 602.06f), seconds);
}

/* ---- the thread ---- */

static MUSIC_TIME music_now(performance *self) { return to_music(self, clock_now()); }

/* The segment that others follow at a time. */
static state *leader_at(performance *self, MUSIC_TIME time)
{
	state *found = NULL;
	DWORD index;
	for (index = 0; index < self->state_count; ++index) {
		state *const one = self->states[index];
		if ((one->primary || (one->control && !found)) && !one->after && one->start <= time && one->end > time)
			found = one;
	}
	return found;
}

static void drop_state(performance *self, DWORD index)
{
	state *const gone = self->states[index];
	memmove(&self->states[index], &self->states[index + 1], (--self->state_count - index) * sizeof *self->states);
	close_state(gone);
	gone->performance = NULL;
	thing_release(&gone->thing);
}

static void play_on(performance *self)
{
	const MUSIC_TIME now = music_now(self);
	const MUSIC_TIME until = to_music(self, clock_now() + (REFERENCE_TIME)self->prepare * 10000);
	MUSIC_TIME last = now;
	DWORD index;
	BOOL primary = FALSE;
	for (index = 0; index < self->state_count; ++index)
		advance_state(self->states[index], until);
	/* A state stays until its messages are over, for a moment longer than it sounds. */
	for (index = self->state_count; index--;) {
		state *const one = self->states[index];
		if (one->primary && (!one->over || one->end > now))
			primary = TRUE;
		if (one->over && one->primary)
			last = max(last, one->end);
		if (one->over && one->end + DMUS_PPQ < now)
			drop_state(self, index);
	}
	if (self->sounding && !primary) {
		self->sounding = FALSE;
		notify(self, NULL, &GUID_NOTIFICATION_PERFORMANCE, DMUS_NOTIFICATION_MUSICSTOPPED, last, 0, 0);
	}
}

static DWORD WINAPI performance_main(void *parameter)
{
	performance *const self = parameter;
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
	while (!self->over) {
		EnterCriticalSection(&self->lock);
		play_on(self);
		LeaveCriticalSection(&self->lock);
		deliver_due(self);
		WaitForSingleObject(self->wake, 5);
	}
	return 0;
}

/* ---- life ---- */

static HRESULT start_performance(performance *self, IDirectMusic **music, IDirectSound *output, HWND window)
{
	HRESULT status;
	if (self->ready)
		return DMUS_E_ALREADY_INITED;
	if (!output && music && *music)
		output = output_of(*music);
	if (FAILED(status = open_output(output, window, &self->output)))
		return status;
	self->window = window;
	if (music && *music) {
		self->music = *music;
		IDirectMusic_AddRef(self->music);
	} else if (FAILED(status = new_music(&IID_IDirectMusic, (void **)&self->music))) {
		return status;
	}
	IDirectMusic_SetDirectSound(self->music, self->output, window);
	if (music && !*music) {
		*music = self->music;
		IDirectMusic_AddRef(*music);
	}
	if (!(self->tempos = LocalAlloc(LPTR, sizeof *self->tempos)) || !(self->wake = CreateEventW(NULL, FALSE, FALSE, NULL)))
		return E_OUTOFMEMORY;
	self->tempo_count = 1;
	self->tempos[0].tempo = 120;
	self->tempos[0].time = clock_now();
	self->ready = TRUE;
	self->over = FALSE;
	if (!(self->thread = CreateThread(NULL, 0, performance_main, self, 0, NULL))) {
		self->ready = FALSE;
		return E_OUTOFMEMORY;
	}
	return S_OK;
}

static HRESULT WINAPI performance_init(IDirectMusicPerformance8 *self, IDirectMusic **music, IDirectSound *output, HWND window)
{
	return start_performance(of_performance(self), music, output, window);
}

static HRESULT WINAPI performance_close(IDirectMusicPerformance8 *face)
{
	performance *const self = of_performance(face);
	DWORD index;
	if (self->thread) {
		self->over = TRUE;
		SetEvent(self->wake);
		if (WaitForSingleObject(self->thread, GetCurrentThreadId() == GetThreadId(self->thread) ? 0 : INFINITE) == WAIT_OBJECT_0)
			CloseHandle(self->thread);
		self->thread = NULL;
	}
	EnterCriticalSection(&self->lock);
	self->ready = FALSE;
	while (self->state_count) {
		self->states[0]->over = TRUE;
		drop_state(self, 0);
	}
	LocalFree(self->states);
	self->states = NULL;
	drop_messages(&self->queue);
	drop_messages(&self->notes);
	if (self->usual) {
		path *const usual = self->usual;
		self->usual = NULL;
		if (!usual->holds)
			usual->performance = NULL;
		thing_release(&usual->thing);
	}
	for (index = 0; index < self->port_count; ++index)
		if (engine_of(self->ports[index]))
			engine_silence(engine_of(self->ports[index]));
	while (self->port_count) {
		IDirectMusicPort_Release(self->ports[self->port_count - 1]);
		--self->port_count;
	}
	LocalFree(self->ports);
	self->ports = NULL;
	LocalFree(self->blocks);
	self->blocks = NULL;
	self->block_count = 0;
	LocalFree(self->tempos);
	self->tempos = NULL;
	self->tempo_count = 0;
	if (self->graph)
		IDirectMusicGraph_Release(self->graph);
	self->graph = NULL;
	if (self->music)
		IDirectMusic_Release(self->music);
	self->music = NULL;
	if (self->output)
		IDirectSound_Release(self->output);
	self->output = NULL;
	if (self->wake)
		CloseHandle(self->wake);
	self->wake = NULL;
	self->notify = NULL;
	self->type_count = 0;
	self->sounding = FALSE;
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

/* ---- when to begin ---- */

static MUSIC_TIME up_to(MUSIC_TIME time, MUSIC_TIME base, MUSIC_TIME unit)
{
	const MUSIC_TIME past = (time - base) % unit;
	return past > 0 ? time + unit - past : time - past;
}

/* The time that a program means: 0 is as soon as it can be, and the flags put it on a beat or on the end of what plays. */
static MUSIC_TIME resolve(performance *self, MUSIC_TIME time, DWORD flags)
{
	const REFERENCE_TIME now = clock_now();
	const REFERENCE_TIME soon = now + (flags & DMUS_SEGF_AFTERPREPARETIME ? (REFERENCE_TIME)self->prepare * 10000 : LATENCY + self->bumper * 5000LL);
	const MUSIC_TIME first = to_music(self, soon);
	const state *leader;
	if (time < first)
		time = first;
	leader = leader_at(self, time);
	if (flags & (DMUS_SEGF_GRID | DMUS_SEGF_BEAT | DMUS_SEGF_MEASURE)) {
		DMUS_TIMESIGNATURE signature = {0, 4, 4, 4};
		MUSIC_TIME next, base = leader ? leader->offset : 0;
		if (leader && SUCCEEDED(segment_param(leader->segment, &GUID_TimeSignature, ~0u, 0, max(time - leader->offset, 0), &next, &signature)))
			base = max(time, leader->offset) + signature.mtTime;
		return up_to(time, base, flags & DMUS_SEGF_MEASURE ? measure_of(&signature) : flags & DMUS_SEGF_BEAT ? beat_of(&signature) : grid_of(&signature));
	}
	if (leader && flags & DMUS_SEGF_MARKER) {
		MUSIC_TIME marker = 0, next;
		if (SUCCEEDED(segment_param(leader->segment, &GUID_Play_Marker, ~0u, 0, max(time - leader->offset, 0), &next, &marker)))
			return max(time, leader->offset) + marker;
	}
	if (leader && flags & (DMUS_SEGF_SEGMENTEND | DMUS_SEGF_MARKER))
		return leader->over ? leader->end : leader->offset + leader->segment->length;
	return time;
}

static MUSIC_TIME given_time(performance *self, LONGLONG time, DWORD flags)
{
	return !time ? 0 : flags & DMUS_SEGF_REFTIME ? to_music(self, time) : (MUSIC_TIME)time;
}

/* ---- playing ---- */

static HRESULT play(performance *self, segment *segment, DWORD flags, LONGLONG when, path *path, IUnknown *instead, IDirectMusicSegmentState **out)
{
	const BOOL primary = !(flags & DMUS_SEGF_SECONDARY);
	state **grown, *made, *last = NULL;
	DWORD index;
	HRESULT status;
	if (!self->ready)
		return DMUS_E_NO_MASTER_CLOCK;
	if (flags & DMUS_SEGF_DEFAULT)
		flags |= segment->resolution;
	if (FAILED(status = new_state(self, segment, path, &made)))
		return status;
	grown = self->states ? LocalReAlloc(self->states, (self->state_count + 1) * sizeof *grown, LMEM_MOVEABLE) : LocalAlloc(LMEM_FIXED, sizeof *grown);
	if (!grown) {
		thing_release(&made->thing);
		return E_OUTOFMEMORY;
	}
	self->states = grown;
	made->primary = primary;
	made->control = primary || flags & DMUS_SEGF_CONTROL;
	made->flags = flags;
	made->start = resolve(self, given_time(self, when, flags), flags);
	for (index = 0; index < self->state_count; ++index)
		if (self->states[index]->primary && (!self->states[index]->over || self->states[index]->end > made->start))
			last = self->states[index];
	if (primary && flags & DMUS_SEGF_QUEUE && last) {
		made->after = last;
		thing_reference(&last->thing);
	} else if (primary) {
		/* A primary segment takes the place of the one before it, and of all that wait for that one. */
		for (index = 0; index < self->state_count; ++index)
			if (self->states[index]->primary)
				end_state(self->states[index], self->states[index]->after ? self->states[index]->start : made->start);
	}
	if (instead) {
		state *const from = state_of(instead);
		const struct segment *const whole = segment_of(instead);
		for (index = 0; index < self->state_count; ++index)
			if (self->states[index] == from || (whole && self->states[index]->segment == whole) || (path && self->states[index]->path == path_of(self, instead)))
				end_state(self->states[index], made->start);
	}
	self->states[self->state_count++] = made;
	if (out) {
		thing_reference(&made->thing);
		*out = (IDirectMusicSegmentState *)made;
	}
	SetEvent(self->wake);
	return S_OK;
}

static HRESULT WINAPI performance_play(IDirectMusicPerformance8 *face, IDirectMusicSegment *given, DWORD flags, __int64 when, IDirectMusicSegmentState **out)
{
	performance *const self = of_performance(face);
	segment *const segment = segment_of((IUnknown *)given);
	HRESULT status;
	if (out)
		*out = NULL;
	if (!segment)
		return given ? E_INVALIDARG : E_POINTER;
	EnterCriticalSection(&self->lock);
	status = play(self, segment, flags, when, self->usual, NULL, out);
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI performance_play_more(IDirectMusicPerformance8 *face, IUnknown *source, WCHAR *name, IUnknown *transition, DWORD flags, __int64 when,
	IDirectMusicSegmentState **out, IUnknown *from, IUnknown *way)
{
	performance *const self = of_performance(face);
	segment *const segment = segment_of(source);
	path *used, *own = NULL;
	HRESULT status = S_OK;
	(void)name, (void)transition;
	if (out)
		*out = NULL;
	if (!segment)
		return source ? E_INVALIDARG : E_POINTER;
	EnterCriticalSection(&self->lock);
	used = path_of(self, way);
	if (!way && flags & DMUS_SEGF_USE_AUDIOPATH && segment->config) {
		DWORD type, channels;
		read_config(segment->config, &type, &channels);
		if (SUCCEEDED(status = new_path(self, type, channels, TRUE, &own)))
			used = own;
	}
	if (SUCCEEDED(status))
		status = play(self, segment, flags, when, used, from, out);
	if (own)
		thing_release(&own->thing);
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT stop(performance *self, const segment *segment, const state *one, const path *way, LONGLONG when, DWORD flags)
{
	MUSIC_TIME time;
	DWORD index;
	const BOOL all = !segment && !one && !way;
	EnterCriticalSection(&self->lock);
	if (!self->ready) {
		LeaveCriticalSection(&self->lock);
		return DMUS_E_NO_MASTER_CLOCK;
	}
	time = given_time(self, when, flags);
	if (flags & (DMUS_SEGF_GRID | DMUS_SEGF_BEAT | DMUS_SEGF_MEASURE | DMUS_SEGF_SEGMENTEND | DMUS_SEGF_MARKER | DMUS_SEGF_DEFAULT))
		time = resolve(self, time, flags);
	time = max(time, music_now(self));
	for (index = 0; index < self->state_count; ++index) {
		state *const each = self->states[index];
		if (!all && each != one && each->segment != segment && (!way || each->path != way))
			continue;
		end_state(each, time);
		/* All at once is what a program wants that names nothing. */
		if (all && !when) {
			DWORD block;
			for (block = 0; block < self->block_count; ++block)
				if (self->blocks[block].routes[0].engine)
					engine_silence(self->blocks[block].routes[0].engine);
		}
	}
	LeaveCriticalSection(&self->lock);
	SetEvent(self->wake);
	return S_OK;
}

static HRESULT WINAPI performance_stop(IDirectMusicPerformance8 *self, IDirectMusicSegment *segment, IDirectMusicSegmentState *state, MUSIC_TIME time, DWORD flags)
{
	return stop(of_performance(self), segment_of((IUnknown *)segment), state_of((IUnknown *)state), NULL, time, flags & ~DMUS_SEGF_REFTIME);
}

static HRESULT WINAPI performance_stop_more(IDirectMusicPerformance8 *face, IUnknown *what, __int64 when, DWORD flags)
{
	performance *const self = of_performance(face);
	const segment *const segment = segment_of(what);
	const state *const state = state_of(what);
	return stop(self, segment, state, what && !segment && !state ? path_of(self, what) : NULL, when, flags);
}

static HRESULT WINAPI performance_state(IDirectMusicPerformance8 *face, IDirectMusicSegmentState **out, MUSIC_TIME time)
{
	performance *const self = of_performance(face);
	state *found;
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	found = self->ready ? leader_at(self, time ? time : music_now(self)) : NULL;
	if ((*out = (IDirectMusicSegmentState *)found))
		thing_reference(&found->thing);
	LeaveCriticalSection(&self->lock);
	return found ? S_OK : DMUS_E_NOT_FOUND;
}

static HRESULT WINAPI performance_playing(IDirectMusicPerformance8 *face, IDirectMusicSegment *given, IDirectMusicSegmentState *given_state)
{
	performance *const self = of_performance(face);
	const segment *const segment = segment_of((IUnknown *)given);
	const state *const state = state_of((IUnknown *)given_state);
	HRESULT status = S_FALSE;
	DWORD index;
	if (!self->ready)
		return DMUS_E_NO_MASTER_CLOCK;
	if (!given && !given_state)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	for (index = 0; index < self->state_count; ++index) {
		const struct state *const one = self->states[index];
		if ((one == state || (segment && one->segment == segment)) && !one->after && one->start <= music_now(self) && one->end > music_now(self))
			status = S_OK;
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

/* ---- times ---- */

static HRESULT WINAPI performance_set_prepare(IDirectMusicPerformance8 *self, DWORD time)
{
	of_performance(self)->prepare = time;
	return S_OK;
}

static HRESULT WINAPI performance_prepare(IDirectMusicPerformance8 *self, DWORD *out) { return out ? (*out = of_performance(self)->prepare, S_OK) : E_POINTER; }

static HRESULT WINAPI performance_set_bumper(IDirectMusicPerformance8 *self, DWORD time)
{
	of_performance(self)->bumper = time;
	return S_OK;
}

static HRESULT WINAPI performance_bumper(IDirectMusicPerformance8 *self, DWORD *out) { return out ? (*out = of_performance(self)->bumper, S_OK) : E_POINTER; }

static HRESULT WINAPI performance_to_reference(IDirectMusicPerformance8 *face, MUSIC_TIME time, REFERENCE_TIME *out)
{
	performance *const self = of_performance(face);
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	*out = self->ready ? to_reference(self, time) : 0;
	LeaveCriticalSection(&self->lock);
	return self->ready ? S_OK : DMUS_E_NO_MASTER_CLOCK;
}

static HRESULT WINAPI performance_to_music(IDirectMusicPerformance8 *face, REFERENCE_TIME time, MUSIC_TIME *out)
{
	performance *const self = of_performance(face);
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	*out = self->ready ? to_music(self, time) : 0;
	LeaveCriticalSection(&self->lock);
	return self->ready ? S_OK : DMUS_E_NO_MASTER_CLOCK;
}

static HRESULT WINAPI performance_time(IDirectMusicPerformance8 *face, REFERENCE_TIME *time, MUSIC_TIME *music)
{
	performance *const self = of_performance(face);
	const REFERENCE_TIME now = clock_now();
	if (time)
		*time = now;
	return music ? performance_to_music(face, now, music) : self->ready ? S_OK : DMUS_E_NO_MASTER_CLOCK;
}

static HRESULT WINAPI performance_latency(IDirectMusicPerformance8 *self, REFERENCE_TIME *out)
{
	(void)self;
	return out ? (*out = clock_now() + LATENCY, S_OK) : E_POINTER;
}

static HRESULT WINAPI performance_queue(IDirectMusicPerformance8 *self, REFERENCE_TIME *out)
{
	return out ? (*out = clock_now() + LATENCY + of_performance(self)->bumper * 10000LL, S_OK) : E_POINTER;
}

static HRESULT WINAPI performance_adjust(IDirectMusicPerformance8 *face, REFERENCE_TIME by)
{
	performance *const self = of_performance(face);
	DWORD index;
	if (by < -SECOND || by > SECOND)
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	for (index = 0; index < self->tempo_count; ++index)
		self->tempos[index].time += by - self->adjusted;
	self->adjusted = by;
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

static HRESULT WINAPI performance_resolved(IDirectMusicPerformance8 *face, REFERENCE_TIME time, REFERENCE_TIME *out, DWORD flags)
{
	performance *const self = of_performance(face);
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	if (self->ready)
		*out = to_reference(self, resolve(self, time ? to_music(self, time) : 0, flags));
	LeaveCriticalSection(&self->lock);
	return self->ready ? S_OK : DMUS_E_NO_MASTER_CLOCK;
}

static HRESULT WINAPI performance_to_rhythm(IDirectMusicPerformance8 *self, MUSIC_TIME time, DMUS_TIMESIGNATURE *signature, WORD *measure, BYTE *beat, BYTE *grid,
	short *offset)
{
	(void)self;
	if (!signature || !measure || !beat || !grid || !offset)
		return E_POINTER;
	time -= signature->mtTime;
	*measure = (WORD)(time / measure_of(signature));
	time %= measure_of(signature);
	*beat = (BYTE)(time / beat_of(signature));
	time %= beat_of(signature);
	*grid = (BYTE)(time / grid_of(signature));
	*offset = (short)(time % grid_of(signature));
	return S_OK;
}

static HRESULT WINAPI performance_from_rhythm(IDirectMusicPerformance8 *self, WORD measure, BYTE beat, BYTE grid, short offset, DMUS_TIMESIGNATURE *signature,
	MUSIC_TIME *out)
{
	(void)self;
	if (!signature || !out)
		return E_POINTER;
	*out = signature->mtTime + measure * measure_of(signature) + beat * beat_of(signature) + grid * grid_of(signature) + offset;
	return S_OK;
}

/* ---- messages ---- */

static HRESULT WINAPI performance_send(IDirectMusicPerformance8 *self, DMUS_PMSG *message)
{
	return message ? send_message(of_performance(self), message) : E_POINTER;
}

static HRESULT WINAPI performance_new_message(IDirectMusicPerformance8 *self, ULONG size, DMUS_PMSG **out)
{
	(void)self;
	return out ? new_message(size, out) : E_POINTER;
}

static HRESULT WINAPI performance_drop_message(IDirectMusicPerformance8 *self, DMUS_PMSG *message)
{
	(void)self;
	if (!message)
		return E_POINTER;
	drop_message(message);
	return S_OK;
}

static HRESULT WINAPI performance_copy_message(IDirectMusicPerformance8 *self, DMUS_PMSG *from, DMUS_PMSG **out)
{
	(void)self;
	return from && out ? copy_message(from, out) : E_POINTER;
}

static HRESULT WINAPI performance_graph(IDirectMusicPerformance8 *face, IDirectMusicGraph **out)
{
	performance *const self = of_performance(face);
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	if ((*out = self->graph))
		IDirectMusicGraph_AddRef(*out);
	LeaveCriticalSection(&self->lock);
	return *out ? S_OK : DMUS_E_NOT_FOUND;
}

static HRESULT WINAPI performance_set_graph(IDirectMusicPerformance8 *face, IDirectMusicGraph *graph)
{
	performance *const self = of_performance(face);
	IDirectMusicGraph *before;
	EnterCriticalSection(&self->lock);
	before = self->graph;
	if ((self->graph = graph))
		IDirectMusicGraph_AddRef(graph);
	LeaveCriticalSection(&self->lock);
	if (before)
		IDirectMusicGraph_Release(before);
	return S_OK;
}

static HRESULT WINAPI performance_set_notify(IDirectMusicPerformance8 *self, HANDLE event, REFERENCE_TIME least)
{
	(void)least;
	of_performance(self)->notify = event;
	return S_OK;
}

static HRESULT WINAPI performance_note(IDirectMusicPerformance8 *face, DMUS_NOTIFICATION_PMSG **out)
{
	performance *const self = of_performance(face);
	message *first;
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	if ((first = self->notes))
		self->notes = first->next;
	LeaveCriticalSection(&self->lock);
	*out = first ? (DMUS_NOTIFICATION_PMSG *)&first->public : NULL;
	return first ? S_OK : S_FALSE;
}

static HRESULT WINAPI performance_add_type(IDirectMusicPerformance8 *face, REFGUID type)
{
	performance *const self = of_performance(face);
	HRESULT status;
	EnterCriticalSection(&self->lock);
	status = add_type(&self->types, &self->type_count, type);
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI performance_remove_type(IDirectMusicPerformance8 *face, REFGUID type)
{
	performance *const self = of_performance(face);
	HRESULT status;
	EnterCriticalSection(&self->lock);
	status = remove_type(self->types, &self->type_count, type);
	LeaveCriticalSection(&self->lock);
	return status;
}

/* ---- ports ---- */

static HRESULT keep_port(performance *self, IDirectMusicPort *port)
{
	IDirectMusicPort **const grown = self->ports ? LocalReAlloc(self->ports, (self->port_count + 1) * sizeof *grown, LMEM_MOVEABLE) :
		LocalAlloc(LMEM_FIXED, sizeof *grown);
	if (!grown)
		return E_OUTOFMEMORY;
	self->ports = grown;
	grown[self->port_count] = port;
	IDirectMusicPort_AddRef(port);
	++self->port_count;
	return S_OK;
}

static HRESULT WINAPI performance_add_port(IDirectMusicPerformance8 *face, IDirectMusicPort *port)
{
	performance *const self = of_performance(face);
	const BOOL usual = !port;
	HRESULT status = S_OK;
	if (!self->ready)
		return DMUS_E_NOT_INIT;
	if (self->usual)
		return DMUS_E_AUDIOPATHS_IN_USE;
	if (usual) {
		const DMUS_PORTPARAMS params = {.dwSize = sizeof params, .dwValidParams = DMUS_PORTPARAMS_CHANNELGROUPS, .dwChannelGroups = 1};
		if (FAILED(status = new_port(self->output, &params, FALSE, &port)))
			return status;
	} else {
		IDirectMusicPort_AddRef(port);
	}
	IDirectMusicPort_Activate(port, TRUE);
	EnterCriticalSection(&self->lock);
	status = keep_port(self, port);
	if (SUCCEEDED(status) && usual && !add_block(self, 0, port, 1))
		status = E_OUTOFMEMORY;
	apply_volumes(self, 0);
	LeaveCriticalSection(&self->lock);
	IDirectMusicPort_Release(port);
	return status;
}

static HRESULT WINAPI performance_remove_port(IDirectMusicPerformance8 *face, IDirectMusicPort *port)
{
	performance *const self = of_performance(face);
	HRESULT status = DMUS_E_NOT_FOUND;
	DWORD index;
	if (!port)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	for (index = 0; index < self->port_count; ++index)
		if (self->ports[index] == port) {
			remove_routes(self, port);
			self->ports[index] = self->ports[--self->port_count];
			IDirectMusicPort_Release(port);
			status = S_OK;
			break;
		}
	LeaveCriticalSection(&self->lock);
	return status;
}

static BOOL has_port(const performance *self, const IDirectMusicPort *port)
{
	DWORD index;
	for (index = 0; index < self->port_count; ++index)
		if (self->ports[index] == port)
			return TRUE;
	return FALSE;
}

static HRESULT WINAPI performance_assign_block(IDirectMusicPerformance8 *face, DWORD block, IDirectMusicPort *port, DWORD group)
{
	performance *const self = of_performance(face);
	HRESULT status;
	if (!port)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	status = self->usual ? DMUS_E_AUDIOPATHS_IN_USE : !has_port(self, port) ? E_INVALIDARG : add_block(self, block, port, group) ? S_OK : E_OUTOFMEMORY;
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI performance_assign(IDirectMusicPerformance8 *face, DWORD channel, IDirectMusicPort *port, DWORD group, DWORD number)
{
	performance *const self = of_performance(face);
	HRESULT status;
	if (!port)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	status = self->usual ? DMUS_E_AUDIOPATHS_IN_USE : number > 15 || !has_port(self, port) ? E_INVALIDARG :
		set_route(self, channel, port, group, number) ? S_OK : E_OUTOFMEMORY;
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI performance_channel(IDirectMusicPerformance8 *face, DWORD channel, IDirectMusicPort **port, DWORD *group, DWORD *number)
{
	performance *const self = of_performance(face);
	const route *to;
	EnterCriticalSection(&self->lock);
	to = route_of(self, channel);
	if (to && to->port) {
		if (port) {
			*port = to->port;
			IDirectMusicPort_AddRef(*port);
		}
		if (group)
			*group = to->group;
		if (number)
			*number = to->number;
	}
	LeaveCriticalSection(&self->lock);
	return to && to->port ? S_OK : E_INVALIDARG;
}

static HRESULT WINAPI performance_download(IDirectMusicPerformance8 *self, IDirectMusicInstrument *instrument, DWORD channel,
	IDirectMusicDownloadedInstrument **out, DMUS_NOTERANGE *ranges, DWORD range_count, IDirectMusicPort **port, DWORD *group, DWORD *number)
{
	IDirectMusicPort *to = NULL;
	HRESULT status = performance_channel(self, channel, &to, group, number);
	if (FAILED(status))
		return status;
	status = IDirectMusicPort_DownloadInstrument(to, instrument, out, ranges, range_count);
	if (port && SUCCEEDED(status))
		*port = to;
	else
		IDirectMusicPort_Release(to);
	return status;
}

static HRESULT WINAPI performance_invalidate(IDirectMusicPerformance8 *face, MUSIC_TIME time, DWORD flags)
{
	performance *const self = of_performance(face);
	DWORD index;
	(void)flags;
	EnterCriticalSection(&self->lock);
	for (index = 0; self->ready && index < self->state_count; ++index) {
		state *const one = self->states[index];
		const MUSIC_TIME from = max(time, to_music(self, clock_now() + LATENCY));
		/* What was made for later is made again, with whatever has changed since. */
		if (!one->begun || one->over || from - one->offset >= one->next || from < one->offset + one->segment->loop_start)
			continue;
		flush_state(self, one, from);
		one->next = from - one->offset;
		one->dirty = TRUE;
	}
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

/* ---- parameters ---- */

static HRESULT WINAPI performance_param(IDirectMusicPerformance8 *face, REFGUID type, DWORD group, DWORD index, MUSIC_TIME time, MUSIC_TIME *next, void *param)
{
	performance *const self = of_performance(face);
	const state *leader;
	HRESULT status = DMUS_E_TRACK_NOT_FOUND;
	if (!type)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	if (!self->ready) {
		LeaveCriticalSection(&self->lock);
		return DMUS_E_NO_MASTER_CLOCK;
	}
	if ((leader = leader_at(self, time))) {
		const MUSIC_TIME repeat = leader->segment->loop_end ? leader->segment->loop_end - leader->segment->loop_start : leader->segment->length;
		MUSIC_TIME at = time - leader->offset;
		/* The performance is ahead of what is heard: an earlier repetition may be meant. */
		while (at < leader->segment->loop_start && leader->repeated && repeat > 0)
			at += repeat;
		status = segment_param(leader->segment, type, group, index, max(at, 0), next, param);
	}
	if (FAILED(status) && param && same(type, &GUID_TempoParam)) {
		((DMUS_TEMPO_PARAM *)param)->dblTempo = tempo_at(self, time, next);
		((DMUS_TEMPO_PARAM *)param)->mtTime = 0;
		status = S_OK;
	} else if (FAILED(status) && param && same(type, &GUID_TimeSignature)) {
		const DMUS_TIMESIGNATURE usual = {0, 4, 4, 4};
		*(DMUS_TIMESIGNATURE *)param = usual;
		if (next)
			*next = 0;
		status = S_OK;
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI performance_param_more(IDirectMusicPerformance8 *self, REFGUID type, DWORD track, DWORD group, DWORD index, MUSIC_TIME time,
	MUSIC_TIME *next, void *param)
{
	const state *const state = state_of_track(of_performance(self), track);
	if (type && state && SUCCEEDED(segment_param(state->segment, type, group, index, max(time - state->offset, 0), next, param)))
		return S_OK;
	return performance_param(self, type, group, index, time, next, param);
}

static HRESULT WINAPI performance_set_param(IDirectMusicPerformance8 *face, REFGUID type, DWORD group, DWORD index, MUSIC_TIME time, void *param)
{
	performance *const self = of_performance(face);
	const state *leader;
	HRESULT status = DMUS_E_TRACK_NOT_FOUND;
	if (!type)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	if (self->ready && (leader = leader_at(self, time)))
		status = IDirectMusicSegment_SetParam((IDirectMusicSegment *)leader->segment, type, group, index, max(time - leader->offset, 0), param);
	if (self->ready && FAILED(status) && param && same(type, &GUID_TempoParam))
		status = set_tempo(self, time, ((DMUS_TEMPO_PARAM *)param)->dblTempo, 0);
	LeaveCriticalSection(&self->lock);
	return status;
}

/* Where a value of the whole performance is kept. */
static void *global_of(performance *self, REFGUID type, DWORD *size)
{
	if (same(type, &GUID_PerfMasterTempo))
		return *size = sizeof self->master_tempo, &self->master_tempo;
	if (same(type, &GUID_PerfMasterVolume))
		return *size = sizeof self->master_volume, &self->master_volume;
	if (same(type, &GUID_PerfMasterGrooveLevel))
		return *size = sizeof self->master_groove, &self->master_groove;
	if (same(type, &GUID_PerfAutoDownload))
		return *size = sizeof self->auto_download, &self->auto_download;
	return NULL;
}

static HRESULT WINAPI performance_global(IDirectMusicPerformance8 *self, REFGUID type, void *param, DWORD size)
{
	DWORD whole;
	const void *kept;
	if (!type || !param)
		return E_POINTER;
	if (!(kept = global_of(of_performance(self), type, &whole)) || size < whole)
		return E_INVALIDARG;
	memcpy(param, kept, whole);
	return S_OK;
}

static HRESULT WINAPI performance_set_global(IDirectMusicPerformance8 *face, REFGUID type, void *param, DWORD size)
{
	performance *const self = of_performance(face);
	DWORD whole;
	void *kept;
	if (!type || !param)
		return E_POINTER;
	if (!(kept = global_of(self, type, &whole)) || size < whole)
		return E_INVALIDARG;
	if (kept == &self->master_tempo && !(*(float *)param >= DMUS_MASTERTEMPO_MIN && *(float *)param <= DMUS_MASTERTEMPO_MAX))
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	if (kept == &self->master_tempo && self->ready) {
		/* What has been played stays where it was: the new speed counts from now on. */
		const MUSIC_TIME now = music_now(self);
		const double tempo = tempo_at(self, now, NULL);
		self->tempos[0].time = to_reference(self, now);
		self->tempos[0].music = now;
		memcpy(kept, param, whole);
		while (self->tempo_count > 1 && self->tempos[1].music <= now)
			memmove(&self->tempos[1], &self->tempos[2], (--self->tempo_count - 1) * sizeof *self->tempos);
		set_tempo(self, now, tempo, 0);
	} else {
		memcpy(kept, param, whole);
	}
	if (kept == &self->master_volume)
		apply_volumes(self, 0);
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

/* ---- harmony ---- */

static HRESULT WINAPI performance_to_value(IDirectMusicPerformance8 *self, BYTE note, DMUS_CHORD_KEY *chord, BYTE mode, BYTE level, WORD *out)
{
	(void)self;
	if (!out || (!chord && mode != DMUS_PLAYMODE_NONE))
		return E_POINTER;
	return note > 127 ? E_INVALIDARG : value_of(note, chord, mode, level, out);
}

static HRESULT WINAPI performance_to_note(IDirectMusicPerformance8 *self, WORD value, DMUS_CHORD_KEY *chord, BYTE mode, BYTE level, BYTE *out)
{
	(void)self;
	return !out || (!chord && mode != DMUS_PLAYMODE_NONE) ? E_POINTER : note_of(value, chord, mode, level, out);
}

/* ---- audio paths ---- */

static HRESULT WINAPI performance_init_audio(IDirectMusicPerformance8 *face, IDirectMusic **music, IDirectSound **output, HWND window, DWORD type,
	DWORD channels, DWORD flags, DMUS_AUDIOPARAMS *params)
{
	performance *const self = of_performance(face);
	HRESULT status = start_performance(self, music, output ? *output : NULL, window);
	(void)flags;
	if (FAILED(status))
		return status;
	if (output && !*output) {
		*output = self->output;
		IDirectSound_AddRef(*output);
	}
	if (params) {
		params->dwValidData &= DMUS_AUDIOPARAMS_FEATURES | DMUS_AUDIOPARAMS_VOICES | DMUS_AUDIOPARAMS_SAMPLERATE | DMUS_AUDIOPARAMS_DEFAULTSYNTH;
		params->dwSampleRate = 44100;
	}
	if (!type)
		return S_OK;
	EnterCriticalSection(&self->lock);
	status = new_path(self, type, channels, TRUE, &self->usual);
	LeaveCriticalSection(&self->lock);
	if (FAILED(status))
		performance_close(face);
	return status;
}

static HRESULT WINAPI performance_new_path(IDirectMusicPerformance8 *face, IUnknown *config, BOOL active, IDirectMusicAudioPath **out)
{
	performance *const self = of_performance(face);
	DWORD type, channels;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!config)
		return E_POINTER;
	read_config(config, &type, &channels);
	EnterCriticalSection(&self->lock);
	status = self->ready ? new_path(self, type, channels, active, (path **)out) : DMUS_E_NOT_INIT;
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI performance_standard_path(IDirectMusicPerformance8 *face, DWORD type, DWORD channels, BOOL active, IDirectMusicAudioPath **out)
{
	performance *const self = of_performance(face);
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	EnterCriticalSection(&self->lock);
	status = self->ready ? new_path(self, type, channels, active, (path **)out) : DMUS_E_NOT_INIT;
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI performance_set_usual(IDirectMusicPerformance8 *face, IDirectMusicAudioPath *given)
{
	performance *const self = of_performance(face);
	path *const used = given ? path_of(self, (IUnknown *)given) : NULL, *before;
	if (given && !used)
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	before = self->usual;
	if ((self->usual = used))
		thing_reference(&used->thing);
	LeaveCriticalSection(&self->lock);
	if (before)
		thing_release(&before->thing);
	return S_OK;
}

static HRESULT WINAPI performance_usual(IDirectMusicPerformance8 *face, IDirectMusicAudioPath **out)
{
	performance *const self = of_performance(face);
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	if ((*out = (IDirectMusicAudioPath *)self->usual))
		IDirectMusicAudioPath_AddRef(*out);
	LeaveCriticalSection(&self->lock);
	return *out ? S_OK : DMUS_E_NO_AUDIOPATH;
}

static IDirectMusicPerformance8Vtbl performance_table = {IDENTITY(IDirectMusicPerformance8), performance_init, performance_play, performance_stop,
	performance_state, performance_set_prepare, performance_prepare, performance_set_bumper, performance_bumper, performance_send, performance_to_reference,
	performance_to_music, performance_playing, performance_time, performance_new_message, performance_drop_message, performance_graph, performance_set_graph,
	performance_set_notify, performance_note, performance_add_type, performance_remove_type, performance_add_port, performance_remove_port,
	performance_assign_block, performance_assign, performance_channel, performance_download, performance_invalidate, performance_param, performance_set_param,
	performance_global, performance_set_global, performance_latency, performance_queue, performance_adjust, performance_close, performance_resolved,
	performance_to_value, performance_to_note, performance_to_rhythm, performance_from_rhythm, performance_init_audio, performance_play_more,
	performance_stop_more, performance_copy_message, performance_new_path, performance_standard_path, performance_set_usual, performance_usual,
	performance_param_more};

/* ---- the performance as the graph that leads to its output ---- */

static performance *of_way(IDirectMusicGraph *self) { return CONTAINING_RECORD(self, performance, as_graph); }
static HRESULT WINAPI way_query(IDirectMusicGraph *self, REFIID iid, void **out) { return thing_query(&of_way(self)->thing, iid, out); }
static ULONG WINAPI way_reference(IDirectMusicGraph *self) { return thing_reference(&of_way(self)->thing); }
static ULONG WINAPI way_release(IDirectMusicGraph *self) { return thing_release(&of_way(self)->thing); }

static HRESULT WINAPI way_stamp(IDirectMusicGraph *self, DMUS_PMSG *message)
{
	HRESULT status;
	if (!message)
		return E_POINTER;
	EnterCriticalSection(&of_way(self)->lock);
	status = stamp_message(of_way(self), message);
	LeaveCriticalSection(&of_way(self)->lock);
	return status;
}

static HRESULT WINAPI way_insert(IDirectMusicGraph *self, IDirectMusicTool *tool, DWORD *channels, DWORD count, LONG place)
{
	(void)self, (void)tool, (void)channels, (void)count, (void)place;
	return E_NOTIMPL;
}

static HRESULT WINAPI way_get(IDirectMusicGraph *self, DWORD index, IDirectMusicTool **out)
{
	(void)self, (void)index, (void)out;
	return E_NOTIMPL;
}

static HRESULT WINAPI way_remove(IDirectMusicGraph *self, IDirectMusicTool *tool)
{
	(void)self, (void)tool;
	return E_NOTIMPL;
}

static IDirectMusicGraphVtbl way_table = {way_query, way_reference, way_release, way_stamp, way_insert, way_get, way_remove};

static void *other_face(thing *self, REFIID iid) { return same(iid, &IID_IDirectMusicGraph) ? &((performance *)self)->as_graph : NULL; }

static void destroy_performance(thing *thing)
{
	performance *const self = (performance *)thing;
	performance_close((IDirectMusicPerformance8 *)self);
	LocalFree(self->types);
	DeleteCriticalSection(&self->lock);
}

static const IID *const performance_faces[] = {&IID_IDirectMusicPerformance, &IID_IDirectMusicPerformance2, &IID_IDirectMusicPerformance8, NULL};
const kind performance_kind = {&CLSID_DirectMusicPerformance, performance_faces, NULL, destroy_performance, other_face};

HRESULT new_performance(REFIID iid, void **out)
{
	performance *const made = new_thing(sizeof *made, &performance_kind, &performance_table);
	if (made) {
		InitializeCriticalSection(&made->lock);
		made->as_graph.lpVtbl = &way_table;
		made->prepare = 1000;
		made->bumper = 50;
		made->master_tempo = 1;
		made->next_block = 0x1000;
		made->next_track = 1;
	}
	return hand_out(made, iid, out);
}
