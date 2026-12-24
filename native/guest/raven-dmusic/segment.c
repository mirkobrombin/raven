/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: segments, the pieces of music that a performance plays. */
#include "play.h"

static segment *of_segment(IDirectMusicSegment8 *self) { return (segment *)self; }

static HRESULT WINAPI segment_length(IDirectMusicSegment8 *self, MUSIC_TIME *out) { return out ? (*out = of_segment(self)->length, S_OK) : E_POINTER; }

static HRESULT WINAPI segment_set_length(IDirectMusicSegment8 *self, MUSIC_TIME length)
{
	segment *const mine = of_segment(self);
	if (length <= mine->start || length < mine->loop_end)
		return DMUS_E_OUT_OF_RANGE;
	mine->length = length;
	return S_OK;
}

static HRESULT WINAPI segment_repeats(IDirectMusicSegment8 *self, DWORD *out) { return out ? (*out = of_segment(self)->repeats, S_OK) : E_POINTER; }

static HRESULT WINAPI segment_set_repeats(IDirectMusicSegment8 *self, DWORD repeats)
{
	of_segment(self)->repeats = repeats;
	return S_OK;
}

static HRESULT WINAPI segment_resolution(IDirectMusicSegment8 *self, DWORD *out) { return out ? (*out = of_segment(self)->resolution, S_OK) : E_POINTER; }

static HRESULT WINAPI segment_set_resolution(IDirectMusicSegment8 *self, DWORD resolution)
{
	of_segment(self)->resolution = resolution;
	return S_OK;
}

/* ---- tracks ---- */

HRESULT add_track(segment *self, IDirectMusicTrack *track, DWORD group, DWORD flags)
{
	track_entry *const grown = self->tracks ? LocalReAlloc(self->tracks, (self->count + 1) * sizeof *grown, LMEM_MOVEABLE) :
		LocalAlloc(LMEM_FIXED, sizeof *grown);
	if (!grown)
		return E_OUTOFMEMORY;
	self->tracks = grown;
	grown[self->count].track = track;
	grown[self->count].group = group;
	grown[self->count].flags = flags;
	grown[self->count++].priority = 0;
	IDirectMusicTrack_AddRef(track);
	IDirectMusicTrack_Init(track, (IDirectMusicSegment *)self);
	return S_OK;
}

static BOOL is_kind(IDirectMusicTrack *track, REFGUID type)
{
	IPersistStream *persist;
	CLSID identity;
	HRESULT status;
	if (same(type, &GUID_DirectMusicAllTypes))
		return TRUE;
	if (FAILED(IDirectMusicTrack_QueryInterface(track, &IID_IPersistStream, (void **)&persist)))
		return FALSE;
	status = IPersistStream_GetClassID(persist, &identity);
	IPersistStream_Release(persist);
	return SUCCEEDED(status) && same(type, &identity);
}

static track_entry *track_at(segment *self, REFGUID type, DWORD group, DWORD index)
{
	DWORD at;
	for (at = 0; at < self->count; ++at)
		if (self->tracks[at].group & group && is_kind(self->tracks[at].track, type) && !index--)
			return &self->tracks[at];
	return NULL;
}

static HRESULT WINAPI segment_track(IDirectMusicSegment8 *self, REFGUID type, DWORD group, DWORD index, IDirectMusicTrack **out)
{
	const track_entry *found;
	if (!type || !out)
		return E_POINTER;
	found = track_at(of_segment(self), type, group, index);
	if ((*out = found ? found->track : NULL))
		IDirectMusicTrack_AddRef(*out);
	return found ? S_OK : DMUS_E_NOT_FOUND;
}

static HRESULT WINAPI segment_group(IDirectMusicSegment8 *self, IDirectMusicTrack *track, DWORD *out)
{
	const segment *const mine = of_segment(self);
	DWORD index;
	if (!track || !out)
		return E_POINTER;
	for (index = 0; index < mine->count; ++index)
		if (mine->tracks[index].track == track)
			return *out = mine->tracks[index].group, S_OK;
	return DMUS_E_NOT_FOUND;
}

static HRESULT WINAPI segment_insert(IDirectMusicSegment8 *self, IDirectMusicTrack *track, DWORD group)
{
	DWORD before;
	if (!track)
		return E_POINTER;
	if (!group)
		return E_INVALIDARG;
	return SUCCEEDED(segment_group(self, track, &before)) ? E_FAIL : add_track(of_segment(self), track, group, DMUS_TRACKCONFIG_DEFAULT);
}

static HRESULT WINAPI segment_remove(IDirectMusicSegment8 *self, IDirectMusicTrack *track)
{
	segment *const mine = of_segment(self);
	DWORD index;
	if (!track)
		return E_POINTER;
	for (index = 0; index < mine->count; ++index)
		if (mine->tracks[index].track == track) {
			memmove(&mine->tracks[index], &mine->tracks[index + 1], (--mine->count - index) * sizeof *mine->tracks);
			IDirectMusicTrack_Release(track);
			return S_OK;
		}
	return S_FALSE;
}

static HRESULT WINAPI segment_play(IDirectMusicSegment8 *self, IDirectMusicSegmentState **out, IDirectMusicPerformance *given, DWORD flags)
{
	performance *const performance = known(given, &performance_kind);
	HRESULT status;
	(void)flags;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!performance)
		return E_POINTER;
	EnterCriticalSection(&performance->lock);
	status = new_state(performance, of_segment(self), NULL, (state **)out);
	LeaveCriticalSection(&performance->lock);
	return status;
}

static HRESULT WINAPI segment_graph(IDirectMusicSegment8 *self, IDirectMusicGraph **out)
{
	if (!out)
		return E_POINTER;
	if (!(*out = of_segment(self)->graph))
		return DMUS_E_NOT_FOUND;
	IDirectMusicGraph_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI segment_set_graph(IDirectMusicSegment8 *self, IDirectMusicGraph *graph)
{
	segment *const mine = of_segment(self);
	if (graph)
		IDirectMusicGraph_AddRef(graph);
	if (mine->graph)
		IDirectMusicGraph_Release(mine->graph);
	mine->graph = graph;
	return S_OK;
}

static HRESULT WINAPI segment_add_type(IDirectMusicSegment8 *self, REFGUID type) { return add_type(&of_segment(self)->types, &of_segment(self)->type_count, type); }

static HRESULT WINAPI segment_remove_type(IDirectMusicSegment8 *self, REFGUID type)
{
	return remove_type(of_segment(self)->types, &of_segment(self)->type_count, type);
}

/* ---- parameters ---- */

HRESULT segment_param(segment *self, REFGUID type, DWORD group, DWORD index, MUSIC_TIME time, MUSIC_TIME *next, void *param)
{
	const BOOL any = index == DMUS_SEG_ANYTRACK;
	HRESULT status = DMUS_E_TRACK_NOT_FOUND;
	DWORD at;
	for (at = 0; at < self->count; ++at) {
		if (!(self->tracks[at].group & group) || !(self->tracks[at].flags & DMUS_TRACKCONFIG_CONTROL_ENABLED) ||
			IDirectMusicTrack_IsParamSupported(self->tracks[at].track, type) != S_OK || (!any && index--))
			continue;
		status = IDirectMusicTrack_GetParam(self->tracks[at].track, type, time, next, param);
		if (!any || SUCCEEDED(status))
			return status;
	}
	return status;
}

static HRESULT WINAPI segment_get_param(IDirectMusicSegment8 *self, REFGUID type, DWORD group, DWORD index, MUSIC_TIME time, MUSIC_TIME *next, void *param)
{
	return type ? segment_param(of_segment(self), type, group, index, time, next, param) : E_POINTER;
}

static HRESULT WINAPI segment_set_param(IDirectMusicSegment8 *self, REFGUID type, DWORD group, DWORD index, MUSIC_TIME time, void *param)
{
	segment *const mine = of_segment(self);
	const BOOL all = index == DMUS_SEG_ALLTRACKS;
	HRESULT status = DMUS_E_TRACK_NOT_FOUND;
	DWORD at;
	if (!type)
		return E_POINTER;
	for (at = 0; at < mine->count; ++at) {
		if (!(mine->tracks[at].group & group) || IDirectMusicTrack_IsParamSupported(mine->tracks[at].track, type) != S_OK || (!all && index--))
			continue;
		status = IDirectMusicTrack_SetParam(mine->tracks[at].track, type, time, param);
		if (!all)
			break;
	}
	return status;
}

/* ---- parts and copies ---- */

static HRESULT WINAPI segment_clone(IDirectMusicSegment8 *self, MUSIC_TIME from, MUSIC_TIME to, IDirectMusicSegment **out)
{
	const segment *const mine = of_segment(self);
	segment *made;
	DWORD index;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!to)
		to = mine->length;
	if (from < 0 || from > mine->length || to <= from || to > mine->length)
		return DMUS_E_OUT_OF_RANGE;
	if (!(made = make_segment()))
		return E_OUTOFMEMORY;
	made->length = to - from;
	made->resolution = mine->resolution;
	made->repeats = mine->repeats;
	made->flags = mine->flags;
	made->lasts = mine->lasts ? (REFERENCE_TIME)(to - from) * mine->lasts / max(mine->length, 1) : 0;
	if (!from && to == mine->length) {
		made->start = mine->start;
		made->loop_start = mine->loop_start;
		made->loop_end = mine->loop_end;
	}
	if ((made->graph = mine->graph))
		IDirectMusicGraph_AddRef(made->graph);
	if ((made->config = mine->config))
		IUnknown_AddRef(made->config);
	for (index = 0; index < mine->count; ++index) {
		IDirectMusicTrack *copy;
		if (FAILED(IDirectMusicTrack_Clone(mine->tracks[index].track, from, to, &copy)))
			continue;
		add_track(made, copy, mine->tracks[index].group, mine->tracks[index].flags);
		IDirectMusicTrack_Release(copy);
	}
	*out = (IDirectMusicSegment *)made;
	return S_OK;
}

static HRESULT WINAPI segment_set_start(IDirectMusicSegment8 *self, MUSIC_TIME start)
{
	if (start < 0 || start >= of_segment(self)->length)
		return DMUS_E_OUT_OF_RANGE;
	of_segment(self)->start = start;
	return S_OK;
}

static HRESULT WINAPI segment_start(IDirectMusicSegment8 *self, MUSIC_TIME *out) { return out ? (*out = of_segment(self)->start, S_OK) : E_POINTER; }

static HRESULT WINAPI segment_set_loop(IDirectMusicSegment8 *self, MUSIC_TIME start, MUSIC_TIME end)
{
	segment *const mine = of_segment(self);
	if ((start || end) && (start < 0 || end <= start || end > mine->length))
		return DMUS_E_OUT_OF_RANGE;
	mine->loop_start = start;
	mine->loop_end = end;
	return S_OK;
}

static HRESULT WINAPI segment_loop(IDirectMusicSegment8 *self, MUSIC_TIME *start, MUSIC_TIME *end)
{
	if (!start || !end)
		return E_POINTER;
	*start = of_segment(self)->loop_start;
	*end = of_segment(self)->loop_end;
	return S_OK;
}

static HRESULT WINAPI segment_channels(IDirectMusicSegment8 *self, DWORD count, DWORD *channels)
{
	(void)self, (void)count;
	return channels ? S_OK : E_POINTER;
}

/* ---- IDirectMusicSegment8 ---- */

static HRESULT WINAPI segment_config(IDirectMusicSegment8 *self, REFGUID type, DWORD group, DWORD index, DWORD on, DWORD off)
{
	segment *const mine = of_segment(self);
	track_entry *found;
	HRESULT status = DMUS_E_TRACK_NOT_FOUND;
	DWORD at;
	if (!type)
		return E_POINTER;
	for (at = index == DMUS_SEG_ALLTRACKS ? 0 : index; (found = track_at(mine, type, group, at)); ++at) {
		found->flags = (found->flags | on) & ~off;
		status = S_OK;
		if (index != DMUS_SEG_ALLTRACKS)
			break;
	}
	return status;
}

static HRESULT WINAPI segment_path_config(IDirectMusicSegment8 *self, IUnknown **out)
{
	if (!out)
		return E_POINTER;
	if (!(*out = of_segment(self)->config))
		return DMUS_E_NO_AUDIOPATH_CONFIG;
	IUnknown_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI segment_compose(IDirectMusicSegment8 *self, MUSIC_TIME time, IDirectMusicSegment *from, IDirectMusicSegment *to, IDirectMusicSegment **out)
{
	(void)self, (void)time, (void)from, (void)to;
	/* No track of the library is one that is composed. */
	if (out)
		*out = NULL;
	return S_OK;
}

static HRESULT move_bands(segment *self, IUnknown *way, BOOL there)
{
	IDirectMusicPerformance *performance;
	HRESULT status;
	if (!way)
		return E_POINTER;
	/* A path leads to its performance; the bands go to the ports of just that path. */
	if (FAILED(IUnknown_QueryInterface(way, &IID_IDirectMusicPerformance, (void **)&performance))) {
		status = segment_set_param((IDirectMusicSegment8 *)self, there ? &GUID_DownloadToAudioPath : &GUID_UnloadFromAudioPath, ~0u, DMUS_SEG_ALLTRACKS, 0, way);
	} else {
		status = segment_set_param((IDirectMusicSegment8 *)self, there ? &GUID_Download : &GUID_Unload, ~0u, DMUS_SEG_ALLTRACKS, 0, performance);
		IDirectMusicPerformance_Release(performance);
	}
	return status == DMUS_E_TRACK_NOT_FOUND ? S_OK : status;
}

static HRESULT WINAPI segment_download(IDirectMusicSegment8 *self, IUnknown *way) { return move_bands(of_segment(self), way, TRUE); }
static HRESULT WINAPI segment_unload(IDirectMusicSegment8 *self, IUnknown *way) { return move_bands(of_segment(self), way, FALSE); }

static IDirectMusicSegment8Vtbl segment_table = {IDENTITY(IDirectMusicSegment8), segment_length, segment_set_length, segment_repeats, segment_set_repeats,
	segment_resolution, segment_set_resolution, segment_track, segment_group, segment_insert, segment_remove, segment_play, segment_graph,
	segment_set_graph, segment_add_type, segment_remove_type, segment_get_param, segment_set_param, segment_clone, segment_set_start, segment_start,
	segment_set_loop, segment_loop, segment_channels, segment_config, segment_path_config, segment_compose, segment_download, segment_unload};

/* ---- files ---- */
