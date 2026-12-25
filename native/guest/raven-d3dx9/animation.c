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

static HRESULT WINAPI controller_add_output(ID3DXAnimationController *iface, const char *name, D3DXMATRIX *matrix, D3DXVECTOR3 *scale,
	D3DXQUATERNION *rotation, D3DXVECTOR3 *translation)
{
	controller *const self = SELF(iface);
	UINT index = 0;
	if (!name)
		return D3DERR_INVALIDCALL;
	while (index < self->output_count && strcmp(self->outputs[index].name, name))
		++index;
	if (index == self->output_count) {
		if (index == self->most_outputs)
			return D3DERR_INVALIDCALL;
		if (!(self->outputs[index].name = copy_text(name)))
			return E_OUTOFMEMORY;
		++self->output_count;
		for (UINT at = 0; at < self->most_tracks; ++at)
			self->tracks[at].matches_known = FALSE;
	}
	output *const own = &self->outputs[index];
	own->matrix = matrix;
	own->scale = scale;
	own->rotation = rotation;
	own->translation = translation;
	return D3D_OK;
}

/* ---- sets ---- */

static UINT place_of(const controller *self, const ID3DXAnimationSet *set)
{
	UINT index = 0;
	while (index < self->set_count && self->sets[index] != set)
		++index;
	return index;
}

static HRESULT WINAPI controller_add_set(ID3DXAnimationController *iface, ID3DXAnimationSet *set)
{
	controller *const self = SELF(iface);
	if (!set || self->set_count == self->most_sets)
		return D3DERR_INVALIDCALL;
	set->lpVtbl->AddRef(set);
	self->sets[self->set_count++] = set;
	return D3D_OK;
}

static HRESULT WINAPI controller_drop_set(ID3DXAnimationController *iface, ID3DXAnimationSet *set)
{
	controller *const self = SELF(iface);
	const UINT index = place_of(self, set);
	if (index == self->set_count)
		return D3DERR_INVALIDCALL;
	memmove(&self->sets[index], &self->sets[index + 1], (--self->set_count - index) * sizeof *self->sets);
	for (UINT at = 0; at < self->most_tracks; ++at)
		if (self->tracks[at].set == set) {
			self->tracks[at].set = NULL;
			self->tracks[at].has_next = FALSE;
		}
	set->lpVtbl->Release(set);
	return D3D_OK;
}

static HRESULT give_set(ID3DXAnimationSet *set, ID3DXAnimationSet **out)
{
	if (set)
		set->lpVtbl->AddRef(set);
	*out = set;
	return D3D_OK;
}

static HRESULT WINAPI controller_get_set(ID3DXAnimationController *iface, UINT index, ID3DXAnimationSet **out)
{
	const controller *const self = SELF(iface);
	return !out || index >= self->set_count ? D3DERR_INVALIDCALL : give_set(self->sets[index], out);
}

static HRESULT WINAPI controller_get_set_by_name(ID3DXAnimationController *iface, const char *name, ID3DXAnimationSet **out)
{
	const controller *const self = SELF(iface);
	if (!name || !out)
		return D3DERR_INVALIDCALL;
	for (UINT index = 0; index < self->set_count; ++index) {
		const char *const own = self->sets[index]->lpVtbl->GetName(self->sets[index]);
		if (own && !strcmp(own, name))
			return give_set(self->sets[index], out);
	}
	return D3DERR_NOTFOUND;
}

/* ---- tracks ---- */

static track *track_of(ID3DXAnimationController *iface, UINT index)
{
	return index < SELF(iface)->most_tracks ? &SELF(iface)->tracks[index] : NULL;
}

static void find_next(track *own, double position, DWORD flags)
{
	own->has_next = own->set && SUCCEEDED(own->set->lpVtbl->GetCallback(own->set, position, flags, &own->next, &own->data));
}

static HRESULT WINAPI controller_set_track_set(ID3DXAnimationController *iface, UINT index, ID3DXAnimationSet *set)
{
	controller *const self = SELF(iface);
	track *const own = track_of(iface, index);
	if (!own || (set && place_of(self, set) == self->set_count))
		return D3DERR_INVALIDCALL;
	/* The controller holds the sets, so the track need not. */
	own->set = set;
	own->matches_known = FALSE;
	find_next(own, own->desc.Position, 0);
	return D3D_OK;
}

static HRESULT WINAPI controller_get_track_set(ID3DXAnimationController *iface, UINT index, ID3DXAnimationSet **out)
{
	const track *const own = track_of(iface, index);
	return !own || !out ? D3DERR_INVALIDCALL : give_set(own->set, out);
}

#define SETTER(name, type, field) \
	static HRESULT WINAPI controller_set_##name(ID3DXAnimationController *iface, UINT index, type value) \
	{ \
		track *const own = track_of(iface, index); \
		if (!own) \
			return D3DERR_INVALIDCALL; \
		own->desc.field = value; \
		return D3D_OK; \
	}

SETTER(priority, D3DXPRIORITY_TYPE, Priority)
SETTER(speed, float, Speed)
SETTER(weight, float, Weight)
SETTER(enable, BOOL, Enable)

static HRESULT WINAPI controller_set_position(ID3DXAnimationController *iface, UINT index, double position)
{
	track *const own = track_of(iface, index);
	if (!own)
		return D3DERR_INVALIDCALL;
	own->desc.Position = position;
	find_next(own, position, 0);
	return D3D_OK;
}

static HRESULT WINAPI controller_set_desc(ID3DXAnimationController *iface, UINT index, D3DXTRACK_DESC *desc)
{
	track *const own = track_of(iface, index);
	if (!own || !desc)
		return D3DERR_INVALIDCALL;
	own->desc = *desc;
	find_next(own, desc->Position, 0);
	return D3D_OK;
}

static HRESULT WINAPI controller_get_desc(ID3DXAnimationController *iface, UINT index, D3DXTRACK_DESC *desc)
{
	const track *const own = track_of(iface, index);
	if (!own || !desc)
		return D3DERR_INVALIDCALL;
	*desc = own->desc;
	return D3D_OK;
}

static HRESULT WINAPI controller_set_blend(ID3DXAnimationController *iface, float blend)
{
	SELF(iface)->blend = blend;
	return D3D_OK;
}

/* ---- events ---- */

static event *event_of(ID3DXAnimationController *iface, D3DXEVENTHANDLE handle)
{
	controller *const self = SELF(iface);
	const UINT index = (handle & 0xffff) - 1;
	return handle && index < self->most_events && self->events[index].handle == handle ? &self->events[index] : NULL;
}
