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
