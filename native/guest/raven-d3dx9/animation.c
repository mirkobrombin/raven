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

static D3DXEVENTHANDLE add_event(ID3DXAnimationController *iface, const D3DXEVENT_DESC *desc, float to)
{
	controller *const self = SELF(iface);
	if (desc->Track != NOTHING && desc->Track >= self->most_tracks)
		return 0;
	for (UINT index = 0; index < self->most_events; ++index) {
		event *const own = &self->events[index];
		if (own->handle)
			continue;
		*own = (event){.desc = *desc, .to = to};
		/* What the place was used for before does not name the new event. */
		self->generation = (self->generation + 1) & 0x7fff;
		own->handle = self->generation << 16 | (index + 1);
		return own->handle;
	}
	return 0;
}

static D3DXEVENTHANDLE WINAPI controller_key_speed(ID3DXAnimationController *iface, UINT index, float speed, double start, double duration,
	D3DXTRANSITION_TYPE transition)
{
	const D3DXEVENT_DESC desc = {.Type = D3DXEVENT_TRACKSPEED, .Track = index, .StartTime = start, .Duration = duration, .Transition = transition, .Speed = speed};
	return index == NOTHING ? 0 : add_event(iface, &desc, speed);
}

static D3DXEVENTHANDLE WINAPI controller_key_weight(ID3DXAnimationController *iface, UINT index, float weight, double start, double duration,
	D3DXTRANSITION_TYPE transition)
{
	const D3DXEVENT_DESC desc = {.Type = D3DXEVENT_TRACKWEIGHT, .Track = index, .StartTime = start, .Duration = duration, .Transition = transition, .Weight = weight};
	return index == NOTHING ? 0 : add_event(iface, &desc, weight);
}

static D3DXEVENTHANDLE WINAPI controller_key_position(ID3DXAnimationController *iface, UINT index, double position, double start)
{
	const D3DXEVENT_DESC desc = {.Type = D3DXEVENT_TRACKPOSITION, .Track = index, .StartTime = start, .Position = position};
	return index == NOTHING ? 0 : add_event(iface, &desc, 0);
}

static D3DXEVENTHANDLE WINAPI controller_key_enable(ID3DXAnimationController *iface, UINT index, BOOL enable, double start)
{
	const D3DXEVENT_DESC desc = {.Type = D3DXEVENT_TRACKENABLE, .Track = index, .StartTime = start, .Enable = enable};
	return index == NOTHING ? 0 : add_event(iface, &desc, 0);
}

static D3DXEVENTHANDLE WINAPI controller_key_blend(ID3DXAnimationController *iface, float blend, double start, double duration,
	D3DXTRANSITION_TYPE transition)
{
	const D3DXEVENT_DESC desc = {.Type = D3DXEVENT_PRIORITYBLEND, .Track = NOTHING, .StartTime = start, .Duration = duration, .Transition = transition,
		.Weight = blend};
	return add_event(iface, &desc, blend);
}

static HRESULT WINAPI controller_unkey(ID3DXAnimationController *iface, D3DXEVENTHANDLE handle)
{
	event *const own = event_of(iface, handle);
	if (!own)
		return D3DERR_INVALIDCALL;
	own->handle = 0;
	return D3D_OK;
}

static void drop_events(controller *self, UINT index)
{
	for (UINT at = 0; at < self->most_events; ++at)
		if (self->events[at].desc.Track == index)
			self->events[at].handle = 0;
}

static HRESULT WINAPI controller_unkey_track(ID3DXAnimationController *iface, UINT index)
{
	if (!track_of(iface, index))
		return D3DERR_INVALIDCALL;
	drop_events(SELF(iface), index);
	return D3D_OK;
}

static HRESULT WINAPI controller_unkey_blends(ID3DXAnimationController *iface)
{
	drop_events(SELF(iface), NOTHING);
	return D3D_OK;
}

static event *running(controller *self, UINT index, D3DXEVENT_TYPE type)
{
	for (UINT at = 0; at < self->most_events; ++at) {
		event *const own = &self->events[at];
		if (own->handle && own->begun && own->desc.Track == index && own->desc.Type == type)
			return own;
	}
	return NULL;
}

/* The first event of a track, or of the blend of priorities, that has not begun; with `after`, the first that starts later than that one. */
static event *upcoming(controller *self, UINT index, const event *after)
{
	event *found = NULL;
	for (UINT at = 0; at < self->most_events; ++at) {
		event *const own = &self->events[at];
		if (own->handle && !own->begun && own != after && own->desc.Track == index && (!after || own->desc.StartTime > after->desc.StartTime) &&
			(!found || own->desc.StartTime < found->desc.StartTime))
			found = own;
	}
	return found;
}

static D3DXEVENTHANDLE WINAPI controller_current(ID3DXAnimationController *iface, UINT index, D3DXEVENT_TYPE type)
{
	const event *const own = track_of(iface, index) ? running(SELF(iface), index, type) : NULL;
	return own ? own->handle : 0;
}

static D3DXEVENTHANDLE WINAPI controller_current_blend(ID3DXAnimationController *iface)
{
	const event *const own = running(SELF(iface), NOTHING, D3DXEVENT_PRIORITYBLEND);
	return own ? own->handle : 0;
}

static D3DXEVENTHANDLE next_event(ID3DXAnimationController *iface, UINT index, D3DXEVENTHANDLE handle)
{
	const event *const after = event_of(iface, handle), *const own = handle && !after ? NULL : upcoming(SELF(iface), index, after);
	return own ? own->handle : 0;
}

static D3DXEVENTHANDLE WINAPI controller_upcoming(ID3DXAnimationController *iface, UINT index, D3DXEVENTHANDLE handle)
{
	return track_of(iface, index) ? next_event(iface, index, handle) : 0;
}

static D3DXEVENTHANDLE WINAPI controller_upcoming_blend(ID3DXAnimationController *iface, D3DXEVENTHANDLE handle)
{
	return next_event(iface, NOTHING, handle);
}

static HRESULT WINAPI controller_validate(ID3DXAnimationController *iface, D3DXEVENTHANDLE handle)
{
	return event_of(iface, handle) ? D3D_OK : E_FAIL;
}

static HRESULT WINAPI controller_event_desc(ID3DXAnimationController *iface, D3DXEVENTHANDLE handle, D3DXEVENT_DESC *desc)
{
	const event *const own = event_of(iface, handle);
	if (!own || !desc)
		return D3DERR_INVALIDCALL;
	*desc = own->desc;
	return D3D_OK;
}

/* ---- time ---- */

/* How far a change is after this part of its duration, and the sum of that since it began. */
static double progress(const event *own, double part)
{
	return own->desc.Transition == D3DXTRANSITION_EASEINEASEOUT ? part * part * (3 - 2 * part) : part;
}

static double summed(const event *own, double part)
{
	return own->desc.Transition == D3DXTRANSITION_EASEINEASEOUT ? part * part * part * (1 - part / 2) : part * part / 2;
}

static double part_of(const event *own, double time)
{
	const double part = own->desc.Duration > 0 ? (time - own->desc.StartTime) / own->desc.Duration : 1;
	return part < 0 ? 0 : part > 1 ? 1 : part;
}

/* Brings a value that an event changes to its state at a time; the event goes when it is over. */
static void settle(event *own, double time, float *value)
{
	if (!own)
		return;
	const double part = part_of(own, time);
	*value = part >= 1 ? own->to : own->from + (own->to - own->from) * (float)progress(own, part);
	if (part >= 1)
		own->handle = 0;
}

static void begin(event *own, event *before, double time, float *value)
{
	settle(before, time, value);
	if (before)
		before->handle = 0;
	own->from = *value;
	own->begun = TRUE;
	settle(own, own->desc.StartTime, value);
}

/* How far a track moves from one time to another, neither of them past the end of what changes its speed. */
static double moved(const track *of, const event *change, double from, double to)
{
	if (!of->desc.Enable)
		return 0;
	if (!change)
		return of->desc.Speed * (to - from);
	const double first = part_of(change, from), last = part_of(change, to);
	return change->desc.Duration * (change->from * (last - first) + (change->to - change->from) * (summed(change, last) - summed(change, first)));
}

/* Events are taken at the time they start even when that has gone by: the track first moves back to it. */
static void advance_track(controller *self, UINT index, double to)
{
	track *const own = &self->tracks[index];
	double now = self->time;
	for (;;) {
		event *const change = running(self, index, D3DXEVENT_TRACKSPEED), *start = upcoming(self, index, NULL);
		double until = to;
		if (start && start->desc.StartTime > to)
			start = NULL;
		if (change)
			until = MIN(until, change->desc.StartTime + change->desc.Duration);
		if (start && start->desc.StartTime <= until)
			until = start->desc.StartTime;
		else
			start = NULL;
		own->desc.Position += moved(own, change, now, until);
		now = until;
		settle(change, now, &own->desc.Speed);
		if (start) {
			event *const speeding = running(self, index, D3DXEVENT_TRACKSPEED), *const weighing = running(self, index, D3DXEVENT_TRACKWEIGHT);
			switch (start->desc.Type) {
			case D3DXEVENT_TRACKSPEED:
				begin(start, speeding, now, &own->desc.Speed);
				break;
			case D3DXEVENT_TRACKWEIGHT:
				begin(start, weighing, now, &own->desc.Weight);
				break;
			case D3DXEVENT_TRACKPOSITION:
				own->desc.Position = start->desc.Position;
				find_next(own, own->desc.Position, 0);
				start->handle = 0;
				break;
			default:
				own->desc.Enable = start->desc.Enable;
				start->handle = 0;
			}
		} else if (now >= to) {
			break;
		}
	}
	settle(running(self, index, D3DXEVENT_TRACKWEIGHT), to, &own->desc.Weight);
}

static void advance_blend(controller *self, double to)
{
	event *start;
	while ((start = upcoming(self, NOTHING, NULL)) && start->desc.StartTime <= to)
		begin(start, running(self, NOTHING, D3DXEVENT_PRIORITYBLEND), start->desc.StartTime, &self->blend);
	settle(running(self, NOTHING, D3DXEVENT_PRIORITYBLEND), to, &self->blend);
}

static BOOL find_matches(const controller *self, track *own)
{
	const UINT count = own->set->lpVtbl->GetNumAnimations(own->set);
	if (own->matches_known && own->matched == count)
		return TRUE;
	if (!own->matches && !(own->matches = ALLOC(self->most_outputs * sizeof *own->matches)))
		return FALSE;
	for (UINT index = 0; index < self->output_count; ++index)
		if (FAILED(own->set->lpVtbl->GetAnimationIndexByName(own->set, self->outputs[index].name, &own->matches[index])))
			own->matches[index] = NOTHING;
	own->matched = count;
	return own->matches_known = TRUE;
}

/* Adds something of this weight to what is there. */
static void mix(mixture *to, const mixture *more)
{
	to->weight += more->weight;
	if (to->weight == more->weight) {
		*to = *more;
		return;
	}
	const float part = more->weight / to->weight;
	const D3DXQUATERNION before = to->rotation;
	D3DXVec3Lerp(&to->scale, &to->scale, &more->scale, part);
	D3DXVec3Lerp(&to->translation, &to->translation, &more->translation, part);
	D3DXQuaternionSlerp(&to->rotation, &before, &more->rotation, part);
}

static void write_output(const output *to, const mixture *from)
{
	/* An output without a matrix is known by its name and never written. */
	if (!to->matrix)
		return;
	if (to->scale)
		*to->scale = from->scale;
	if (to->rotation)
		*to->rotation = from->rotation;
	if (to->translation)
		*to->translation = from->translation;
	D3DXMATRIX turned;
	const float sizes[] = {from->scale.x, from->scale.y, from->scale.z};
	D3DXMatrixRotationQuaternion(&turned, &from->rotation);
	for (UINT row = 0; row < 3; ++row)
		for (UINT column = 0; column < 3; ++column)
			turned.m[row][column] *= sizes[row];
	turned._41 = from->translation.x;
	turned._42 = from->translation.y;
	turned._43 = from->translation.z;
	*to->matrix = turned;
}

static void write_outputs(controller *self)
{
	for (UINT index = 0; index < self->output_count; ++index) {
		mixture groups[2] = {{0}};
		for (UINT at = 0; at < self->most_tracks; ++at) {
			track *const own = &self->tracks[at];
			mixture one = {.weight = own->desc.Weight};
			if (!own->set || !own->desc.Enable || !own->desc.Weight || !find_matches(self, own) || own->matches[index] == NOTHING)
				continue;
			const double position = own->set->lpVtbl->GetPeriodicPosition(own->set, own->desc.Position);
			if (SUCCEEDED(own->set->lpVtbl->GetSRT(own->set, position, own->matches[index], &one.scale, &one.rotation, &one.translation)))
				mix(&groups[own->desc.Priority != D3DXPRIORITY_LOW], &one);
		}
		/* The blend counts only where both priorities have something. */
		if (groups[0].weight && groups[1].weight) {
			groups[0].weight = 1 - self->blend;
			groups[1].weight = self->blend;
			if (self->blend)
				mix(&groups[0], &groups[1]);
			write_output(&self->outputs[index], &groups[0]);
		} else if (groups[0].weight || groups[1].weight) {
			write_output(&self->outputs[index], &groups[groups[0].weight ? 0 : 1]);
		}
	}
}

static HRESULT WINAPI controller_advance(ID3DXAnimationController *iface, double delta, ID3DXAnimationCallbackHandler *handler)
{
	controller *const self = SELF(iface);
	const double to = self->time + delta;
	for (UINT index = 0; index < self->most_tracks; ++index) {
		track *const own = &self->tracks[index];
		const BOOL due = own->desc.Enable && own->has_next && own->next <= own->desc.Position;
		void *const data = own->data;
		/* One key is called for each time, when the track begins to move from it or past it. */
		if (due)
			find_next(own, own->next, D3DXCALLBACK_SEARCH_EXCLUDING_INITIAL_POSITION);
		advance_track(self, index, to);
		if (due && handler)
			handler->lpVtbl->HandleCallback(handler, index, data);
	}
	advance_blend(self, to);
	self->time = to;
	write_outputs(self);
	return D3D_OK;
}

static HRESULT WINAPI controller_reset(ID3DXAnimationController *iface)
{
	controller *const self = SELF(iface);
	for (UINT index = 0; index < self->most_tracks; ++index) {
		track *const own = &self->tracks[index];
		if (!own->set)
			continue;
		const double position = own->set->lpVtbl->GetPeriodicPosition(own->set, own->desc.Position);
		own->next -= own->desc.Position - position;
		own->desc.Position = position;
	}
	for (UINT index = 0; index < self->most_events; ++index)
		self->events[index].desc.StartTime -= self->time;
	self->time = 0;
	return D3D_OK;
}

/* ---- making ---- */

static HRESULT WINAPI controller_clone(ID3DXAnimationController *iface, UINT outputs, UINT sets, UINT tracks, UINT events, ID3DXAnimationController **out)
{
	const controller *const self = SELF(iface);
	ID3DXAnimationController *made = NULL;
	if (!out)
		return D3DERR_INVALIDCALL;
	HRESULT result = D3DXCreateAnimationController(outputs, sets, tracks, events, &made);
	if (FAILED(result) || !made)
		return FAILED(result) ? result : D3DERR_INVALIDCALL;
	controller *const own = SELF(made);
	for (UINT index = 0; SUCCEEDED(result) && index < MIN(self->output_count, outputs); ++index) {
		const output *const one = &self->outputs[index];
		result = controller_add_output(made, one->name, one->matrix, one->scale, one->rotation, one->translation);
	}
	for (UINT index = 0; index < MIN(self->set_count, sets); ++index)
		controller_add_set(made, self->sets[index]);
	for (UINT index = 0; index < MIN(self->most_tracks, tracks); ++index) {
		const track *const from = &self->tracks[index];
		track *const to = &own->tracks[index];
		to->desc = from->desc;
		if (from->set && place_of(own, from->set) < own->set_count) {
			to->set = from->set;
			to->has_next = from->has_next;
			to->next = from->next;
			to->data = from->data;
		}
	}
	for (UINT index = 0, at = 0; index < self->most_events && at < events; ++index) {
		const event *const from = &self->events[index];
		if (!from->handle || (from->desc.Track != NOTHING && from->desc.Track >= tracks))
			continue;
		own->events[at] = *from;
		own->generation = MAX(own->generation, from->handle >> 16);
		own->events[at].handle = (from->handle & ~0xffffu) | (at + 1);
		++at;
	}
	own->time = self->time;
	if (FAILED(result)) {
		made->lpVtbl->Release(made);
		return result;
	}
	*out = made;
	return D3D_OK;
}

static ID3DXAnimationControllerVtbl controller_methods = {
	controller_query, controller_add, controller_release, controller_most_outputs, controller_most_sets, controller_most_tracks, controller_most_events,
	controller_add_output, controller_add_set, controller_drop_set, controller_set_count, controller_get_set, controller_get_set_by_name,
	controller_advance, controller_reset, controller_get_time, controller_set_track_set, controller_get_track_set, controller_set_priority,
	controller_set_speed, controller_set_weight, controller_set_position, controller_set_enable, controller_set_desc, controller_get_desc,
	controller_set_blend, controller_get_blend, controller_key_speed, controller_key_weight, controller_key_position, controller_key_enable,
	controller_key_blend, controller_unkey, controller_unkey_track, controller_unkey_blends, controller_current, controller_current_blend,
	controller_upcoming, controller_upcoming_blend, controller_validate, controller_event_desc, controller_clone,
};

/* A controller without room for one of its parts is not made, which is no failure. */
HRESULT WINAPI D3DXCreateAnimationController(UINT outputs, UINT sets, UINT tracks, UINT events, ID3DXAnimationController **out)
{
	if (!outputs || !sets || !tracks || !events || !out)
		return D3D_OK;
	if (events > 0xfffe || outputs > 0xffffff || sets > 0xffffff || tracks > 0xffffff)
		return E_OUTOFMEMORY;
	controller *const made = ALLOC(sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	*made = (controller){.ID3DXAnimationController_iface.lpVtbl = &controller_methods, .references = 1, .most_outputs = outputs, .most_sets = sets,
		.most_tracks = tracks, .most_events = events};
	made->outputs = ALLOC(outputs * sizeof *made->outputs);
	made->sets = ALLOC(sets * sizeof *made->sets);
	made->tracks = ALLOC(tracks * sizeof *made->tracks);
	made->events = ALLOC(events * sizeof *made->events);
	if (!made->outputs || !made->sets || !made->tracks || !made->events) {
		controller_free(made);
		return E_OUTOFMEMORY;
	}
	*out = &made->ID3DXAnimationController_iface;
	return D3D_OK;
}
