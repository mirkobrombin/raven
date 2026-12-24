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
