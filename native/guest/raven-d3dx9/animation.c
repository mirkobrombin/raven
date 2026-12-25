/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The animation controller: tracks that play animation sets, events that change the tracks, and the outputs all of it is blended into. */
#include "d3dx.h"

/* An animation the set of a track has none of for an output. */
#define NOTHING 0xffffffffu

typedef struct {
	char *name;
	D3DXMATRIX *matrix;
	D3DXVECTOR3 *scale, *translation;
	D3DXQUATERNION *rotation;
} output;

typedef struct {
	D3DXTRACK_DESC desc;
	ID3DXAnimationSet *set;
	/* Which animation of the set each output gets, and how many the set had when that was looked up. */
	UINT *matches, matched;
	BOOL matches_known;
	/* The next key the program is to be called for. */
	BOOL has_next;
	double next;
	void *data;
} track;

typedef struct {
	D3DXEVENTHANDLE handle;    /* 0 while there is no event here */
	D3DXEVENT_DESC desc;
	float to, from;
	BOOL begun;
} event;

typedef struct {
	ID3DXAnimationController ID3DXAnimationController_iface;
	LONG references;
	UINT most_outputs, most_sets, most_tracks, most_events, output_count, set_count;
	output *outputs;
	ID3DXAnimationSet **sets;
	track *tracks;
	event *events;
	UINT generation;
	double time;
	float blend;
} controller;

#define SELF(iface) ((controller *)(iface))

/* Where a part and a scaling and a turning end up while tracks are added to them. */
typedef struct {
	float weight;
	D3DXVECTOR3 scale, translation;
	D3DXQUATERNION rotation;
} mixture;

static void controller_free(controller *self)
{
	for (UINT index = 0; index < self->output_count; ++index)
		FREE(self->outputs[index].name);
	for (UINT index = 0; index < self->set_count; ++index)
		self->sets[index]->lpVtbl->Release(self->sets[index]);
	for (UINT index = 0; self->tracks && index < self->most_tracks; ++index)
		FREE(self->tracks[index].matches);
	FREE(self->outputs);
	FREE(self->sets);
	FREE(self->tracks);
	FREE(self->events);
	FREE(self);
}

COUNTED(controller, controller, ID3DXAnimationController)

static UINT WINAPI controller_most_outputs(ID3DXAnimationController *iface) { return SELF(iface)->most_outputs; }
static UINT WINAPI controller_most_sets(ID3DXAnimationController *iface) { return SELF(iface)->most_sets; }
static UINT WINAPI controller_most_tracks(ID3DXAnimationController *iface) { return SELF(iface)->most_tracks; }
static UINT WINAPI controller_most_events(ID3DXAnimationController *iface) { return SELF(iface)->most_events; }
static UINT WINAPI controller_set_count(ID3DXAnimationController *iface) { return SELF(iface)->set_count; }
static double WINAPI controller_get_time(ID3DXAnimationController *iface) { return SELF(iface)->time; }
static float WINAPI controller_get_blend(ID3DXAnimationController *iface) { return SELF(iface)->blend; }
