/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: bands, which say what instrument each channel plays, and the track that changes them. */
#include "track.h"

/* ---- the band ---- */

static HRESULT WINAPI band_segment(IDirectMusicBand *self, IDirectMusicSegment **out)
{
	const band_item item = {0, 0, (band *)self};
	IDirectMusicTrack *track;
	segment *made;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(made = make_segment()))
		return E_OUTOFMEMORY;
	made->length = 1;
	if (!(track = make_track(&CLSID_DirectMusicBandTrack))) {
		thing_release(&made->thing);
		return E_OUTOFMEMORY;
	}
	thing_reference(&item.band->thing);
	add_item(track, &item);
	add_track(made, track, 1, DMUS_TRACKCONFIG_DEFAULT);
	IDirectMusicTrack_Release(track);
	*out = (IDirectMusicSegment *)made;
	return S_OK;
}

static HRESULT move_band(IDirectMusicBand *self, IDirectMusicPerformance *given, BOOL there)
{
	performance *const performance = known(given, &performance_kind);
	return performance ? download_band((band *)self, performance, NULL, there) : given ? E_INVALIDARG : E_POINTER;
}

static HRESULT WINAPI band_download(IDirectMusicBand *self, IDirectMusicPerformance *performance) { return move_band(self, performance, TRUE); }
static HRESULT WINAPI band_unload(IDirectMusicBand *self, IDirectMusicPerformance *performance) { return move_band(self, performance, FALSE); }

static IDirectMusicBandVtbl band_table = {IDENTITY(IDirectMusicBand), band_segment, band_download, band_unload};

static void empty_band(band *self)
{
	while (self->count)
		if (self->players[--self->count].collection)
			IDirectMusicCollection_Release(self->players[self->count].collection);
	LocalFree(self->players);
	self->players = NULL;
}

HRESULT add_player(band *self, const DMUS_IO_INSTRUMENT *about, IDirectMusicCollection *collection)
{
	player *const grown = self->players ? LocalReAlloc(self->players, (self->count + 1) * sizeof *grown, LMEM_MOVEABLE) :
		LocalAlloc(LMEM_FIXED, sizeof *grown);
	if (!grown)
		return E_OUTOFMEMORY;
	self->players = grown;
	grown[self->count].about = *about;
	if ((grown[self->count++].collection = collection))
		IDirectMusicCollection_AddRef(collection);
	return S_OK;
}

static HRESULT load_band(thing *thing, const chunk *whole, IDirectMusicLoader *loader)
{
	band *const self = (band *)thing;
	chunk list, one, part;
	DWORD at = 0;
	HRESULT result = S_OK;
	if (whole->type != DMUS_FOURCC_BAND_FORM)
		return DMUS_E_INVALID_BAND;
	empty_band(self);
	if (!find_chunk(whole, FOURCC_LIST, DMUS_FOURCC_INSTRUMENTS_LIST, &list))
		return S_OK;
	while (next_chunk(&list, &at, &one)) {
		IDirectMusicCollection *collection = NULL;
		DMUS_IO_INSTRUMENT about;
		if (one.type != DMUS_FOURCC_INSTRUMENT_LIST || !find_chunk(&one, DMUS_FOURCC_INSTRUMENT_CHUNK, 0, &part))
			continue;
		read_struct(&part, &about, sizeof about);
		if (find_chunk(&one, FOURCC_LIST, DMUS_FOURCC_REF_LIST, &part) &&
			FAILED(load_reference(&part, loader, &IID_IDirectMusicCollection, (void **)&collection)))
			result = DMUS_S_PARTIALLOAD;
		add_player(self, &about, collection);
		if (collection)
			IDirectMusicCollection_Release(collection);
	}
	return result;
}

static void destroy_band(thing *self) { empty_band((band *)self); }

static const IID *const band_faces[] = {&IID_IDirectMusicBand, NULL};
static const kind band_object = {&CLSID_DirectMusicBand, band_faces, load_band, destroy_band, NULL};
