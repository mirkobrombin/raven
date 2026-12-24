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
