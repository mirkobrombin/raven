/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: the object of a track, and what is the same for all kinds of them. */
#include "track.h"

/* An item of any kind, for a moment. */
typedef union {
	MUSIC_TIME time;
	double number;
	void *pointer;
	BYTE bytes[256];
} any_item;

/* ---- items ---- */

void *item_of(const track *self, DWORD index) { return self->items + index * self->type->size; }

static MUSIC_TIME time_of(const track *self, DWORD index) { return *(const MUSIC_TIME *)item_of(self, index); }

void *item_at(const track *self, MUSIC_TIME time, MUSIC_TIME *next)
{
	DWORD index = 0;
	while (index < self->count && time_of(self, index) <= time)
		++index;
	if (next)
		*next = index < self->count ? time_of(self, index) - time : 0;
	return index ? item_of(self, index - 1) : NULL;
}

HRESULT put_item(track *self, const void *item)
{
	const DWORD size = self->type->size;
	DWORD at = self->count;
	/* The room doubles, so that a long file is read in time. */
	if (!(self->count & (self->count - 1)) || !self->items) {
		const DWORD room = max(self->count * 2, 1);
		BYTE *const grown = self->items ? LocalReAlloc(self->items, (SIZE_T)room * size, LMEM_MOVEABLE) : LocalAlloc(LMEM_FIXED, (SIZE_T)room * size);
		if (!grown)
			return E_OUTOFMEMORY;
		self->items = grown;
	}
	while (at && time_of(self, at - 1) > *(const MUSIC_TIME *)item)
		--at;
	memmove(self->items + (at + 1) * size, self->items + at * size, (self->count - at) * size);
	memcpy(self->items + at * size, item, size);
	++self->count;
	return S_OK;
}

void clear_items(track *self)
{
	while (self->count) {
		--self->count;
		if (self->type->drop)
			self->type->drop(item_of(self, self->count));
	}
	LocalFree(self->items);
	self->items = NULL;
}

HRESULT load_items(track *self, const chunk *from)
{
	any_item item;
	const BYTE *items;
	DWORD step, count = items_of(from, &step, &items), index;
	HRESULT status = S_OK;
	for (index = 0; index < count && SUCCEEDED(status); ++index) {
		memset(&item, 0, sizeof item);
		memcpy(&item, items + index * step, min(step, self->type->size));
		status = put_item(self, &item);
	}
	return status;
}

/* ---- IDirectMusicTrack8 ---- */

static track *of_track(IDirectMusicTrack8 *self) { return (track *)self; }

static HRESULT WINAPI track_init(IDirectMusicTrack8 *self, IDirectMusicSegment *segment)
{
	(void)self;
	return segment ? S_OK : E_POINTER;
}

static HRESULT WINAPI track_begin(IDirectMusicTrack8 *self, IDirectMusicSegmentState *state, IDirectMusicPerformance *performance, void **data, DWORD id,
	DWORD flags)
{
	const SIZE_T memory = of_track(self)->type->memory;
	(void)state, (void)performance, (void)id, (void)flags;
	if (!data)
		return E_POINTER;
	*data = memory ? LocalAlloc(LPTR, memory) : NULL;
	return memory && !*data ? E_OUTOFMEMORY : S_OK;
}

static HRESULT WINAPI track_end(IDirectMusicTrack8 *self, void *data)
{
	if (of_track(self)->type->memory)
		LocalFree(data);
	return S_OK;
}

static HRESULT WINAPI track_play(IDirectMusicTrack8 *face, void *data, MUSIC_TIME from, MUSIC_TIME to, MUSIC_TIME offset, DWORD flags,
	IDirectMusicPerformance *performance, IDirectMusicSegmentState *given, DWORD id)
{
	track *const self = of_track(face);
	const playing how = {known(performance, &performance_kind), state_of((IUnknown *)given), id, offset};
	DWORD index;
	if (!how.performance || !how.state)
		return E_POINTER;
	if (self->off || flags & DMUS_TRACKF_PLAY_OFF || (self->type->leading && !how.state->control))
		return S_OK;
	if (self->type->run && data)
		self->type->run(self, data, from, to, flags, &how);
	if (!self->type->play)
		return S_OK;
	if (self->type->lasting && flags & (DMUS_TRACKF_START | DMUS_TRACKF_SEEK | DMUS_TRACKF_DIRTY)) {
		const void *const before = item_at(self, from - 1, NULL);
		const MUSIC_TIME *const now = item_at(self, from, NULL);
		if (before && (!now || *now != from))
			self->type->play(self, before, from, &how);
	}
	for (index = 0; index < self->count; ++index) {
		const MUSIC_TIME at = time_of(self, index);
		if (at >= to)
			break;
		if (at >= from)
			self->type->play(self, item_of(self, index), at, &how);
	}
	return S_OK;
}

static HRESULT WINAPI track_supported(IDirectMusicTrack8 *face, REFGUID type)
{
	const track *const self = of_track(face);
	const GUID *const *param;
	if (!type)
		return E_POINTER;
	if (same(type, self->type->kind.identity))
		return S_OK;
	for (param = self->type->params; param && *param; ++param)
		if (same(type, *param))
			return S_OK;
	return DMUS_E_TYPE_UNSUPPORTED;
}

static HRESULT WINAPI track_get(IDirectMusicTrack8 *face, REFGUID type, MUSIC_TIME time, MUSIC_TIME *next, void *param)
{
	track *const self = of_track(face);
	if (!type)
		return E_POINTER;
	if (track_supported(face, type) != S_OK || !self->type->get)
		return DMUS_E_GET_UNSUPPORTED;
	if (next)
		*next = 0;
	return self->off ? DMUS_E_TYPE_DISABLED : self->type->get(self, type, time, next, param);
}

static HRESULT WINAPI track_set(IDirectMusicTrack8 *face, REFGUID type, MUSIC_TIME time, void *param)
{
	track *const self = of_track(face);
	if (!type)
		return E_POINTER;
	if (track_supported(face, type) != S_OK || !self->type->set)
		return DMUS_E_SET_UNSUPPORTED;
	return self->type->set(self, type, time, param);
}

static HRESULT WINAPI track_type(IDirectMusicTrack8 *self, REFGUID type)
{
	(void)self, (void)type;
	/* The performance tells of the segments itself. */
	return S_OK;
}

static IDirectMusicTrack *new_of_kind(const track_kind *type);

static HRESULT WINAPI track_clone(IDirectMusicTrack8 *face, MUSIC_TIME from, MUSIC_TIME to, IDirectMusicTrack **out)
{
	const track *const self = of_track(face);
	track *made;
	DWORD index;
	if (!out)
		return E_POINTER;
	if (!(*out = new_of_kind(self->type)))
		return E_OUTOFMEMORY;
	made = (track *)*out;
	made->off = self->off;
	made->automatic = self->automatic;
	made->scale = self->scale;
	for (index = 0; index < self->count; ++index) {
		any_item item;
		const MUSIC_TIME at = time_of(self, index);
		/* What lasts into the part is there from its beginning. */
		const BOOL lasts = self->type->lasting && at < from && (index + 1 == self->count || time_of(self, index + 1) > from);
		if (at >= to || (at < from && !lasts))
			continue;
		memcpy(&item, item_of(self, index), self->type->size);
		item.time = max(at - from, 0);
		if (self->type->keep && !self->type->keep(&item))
			continue;
		put_item(made, &item);
	}
	return S_OK;
}

static HRESULT WINAPI track_play_clock(IDirectMusicTrack8 *self, void *data, REFERENCE_TIME from, REFERENCE_TIME to, REFERENCE_TIME offset, DWORD flags,
	IDirectMusicPerformance *performance, IDirectMusicSegmentState *state, DWORD id)
{
	(void)self, (void)data, (void)from, (void)to, (void)offset, (void)flags, (void)performance, (void)state, (void)id;
	return DMUS_E_TRACK_NO_CLOCKTIME_SUPPORT;
}

static HRESULT WINAPI track_get_clock(IDirectMusicTrack8 *self, REFGUID type, REFERENCE_TIME time, REFERENCE_TIME *next, void *param, void *data, DWORD flags)
{
	MUSIC_TIME after = 0;
	const HRESULT status = track_get(self, type, (MUSIC_TIME)time, &after, param);
	(void)data;
	if (flags & DMUS_TRACK_PARAMF_CLOCK)
		return DMUS_E_TRACK_NO_CLOCKTIME_SUPPORT;
	if (next)
		*next = after;
	return status;
}

static HRESULT WINAPI track_set_clock(IDirectMusicTrack8 *self, REFGUID type, REFERENCE_TIME time, void *param, void *data, DWORD flags)
{
	(void)data;
	return flags & DMUS_TRACK_PARAMF_CLOCK ? DMUS_E_TRACK_NO_CLOCKTIME_SUPPORT : track_set(self, type, (MUSIC_TIME)time, param);
}

static HRESULT WINAPI track_compose(IDirectMusicTrack8 *self, IUnknown *context, DWORD group, IDirectMusicTrack **out)
{
	(void)self, (void)context, (void)group;
	if (out)
		*out = NULL;
	return E_NOTIMPL;
}

static HRESULT WINAPI track_join(IDirectMusicTrack8 *self, IDirectMusicTrack *other, MUSIC_TIME at, IUnknown *context, DWORD group, IDirectMusicTrack **out)
{
	(void)self, (void)other, (void)at, (void)context, (void)group;
	if (out)
		*out = NULL;
	return E_NOTIMPL;
}

static IDirectMusicTrack8Vtbl track_table = {IDENTITY(IDirectMusicTrack8), track_init, track_begin, track_end, track_play, track_get, track_set,
	track_supported, track_type, track_type, track_clone, track_play_clock, track_get_clock, track_set_clock, track_compose, track_join};

static void destroy_track(thing *self) { clear_items((track *)self); }

/* ---- the kinds ---- */

static const track_kind *const kinds[] = {&sequence_kind, &tempo_kind, &signature_kind, &exclusive_kind, &band_kind, &wave_kind, &chord_kind, &command_kind,
	&mute_kind, &marker_kind, &lyric_kind, &trigger_kind, &style_kind};

static const IID *const track_faces[] = {&IID_IDirectMusicTrack, &IID_IDirectMusicTrack8, NULL};

/* The kinds as objects have them: what is the same for all is filled in once. */
static kind objects[sizeof kinds / sizeof *kinds];

static IDirectMusicTrack *new_of_kind(const track_kind *type)
{
	DWORD index = 0;
	track *made;
	while (kinds[index] != type)
		++index;
	if (!objects[index].identity) {
		objects[index].faces = track_faces;
		objects[index].load = type->kind.load;
		objects[index].destroy = destroy_track;
		objects[index].identity = type->kind.identity;
	}
	if ((made = new_thing(sizeof *made, &objects[index], &track_table)))
		made->type = type;
	return (IDirectMusicTrack *)made;
}

IDirectMusicTrack *make_track(REFCLSID identity)
{
	DWORD index;
	for (index = 0; index < sizeof kinds / sizeof *kinds; ++index)
		if (same(identity, kinds[index]->kind.identity))
			return new_of_kind(kinds[index]);
	return NULL;
}

HRESULT new_track(REFCLSID identity, REFIID iid, void **out)
{
	DWORD index;
	for (index = 0; index < sizeof kinds / sizeof *kinds; ++index)
		if (same(identity, kinds[index]->kind.identity))
			return hand_out(new_of_kind(kinds[index]), iid, out);
	return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT add_item(IDirectMusicTrack *face, const void *item) { return put_item((track *)face, item); }

/* ---- channels ---- */

BOOL place_channel(const playing *how, MUSIC_TIME at, DWORD *channel)
{
	DMUS_MUTE_PARAM mute = {.dwPChannel = *channel, .dwPChannelMap = *channel};
	if (FAILED(segment_param(how->state->segment, &GUID_MuteParam, ~0u, 0, at, NULL, &mute)))
		return TRUE;
	*channel = mute.dwPChannelMap;
	return !mute.fMute;
}
