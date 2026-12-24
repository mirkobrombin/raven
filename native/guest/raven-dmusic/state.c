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
