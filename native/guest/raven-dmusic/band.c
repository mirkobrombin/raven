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

band *band_of(IUnknown *face) { return known(face, &band_object); }
band *make_band(void) { return new_thing(sizeof(band), &band_object, &band_table); }
HRESULT new_band(REFIID iid, void **out) { return hand_out(make_band(), iid, out); }

band *read_band(const chunk *whole, IDirectMusicLoader *loader)
{
	band *const made = make_band();
	if (!made || SUCCEEDED(load_band(&made->thing, whole, loader)))
		return made;
	thing_release(&made->thing);
	return NULL;
}

void connect_band(band *self, IDirectMusicCollection *collection)
{
	DWORD index;
	for (index = 0; index < self->count; ++index) {
		IDirectMusicCollection *const before = self->players[index].collection;
		IDirectMusicCollection_AddRef(collection);
		self->players[index].collection = collection;
		if (before)
			IDirectMusicCollection_Release(before);
	}
}

/* ---- playing it ---- */

static DWORD patch_of(const DMUS_IO_INSTRUMENT *about) { return about->dwFlags & DMUS_IO_INST_ASSIGN_PATCH ? about->dwAssignPatch : about->dwPatch; }

HRESULT download_band(const band *self, performance *performance, path *path, BOOL there)
{
	HRESULT result = S_OK;
	DWORD index;
	for (index = 0; index < self->count; ++index) {
		const player *const player = &self->players[index];
		IDirectMusicInstrument *instrument;
		const route *to;
		engine *engine;
		if (!player->collection)
			continue;
		if (FAILED(IDirectMusicCollection_GetInstrument(player->collection, player->about.dwPatch, &instrument))) {
			result = DMUS_S_PARTIALDOWNLOAD;
			continue;
		}
		EnterCriticalSection(&performance->lock);
		to = path ? NULL : route_of(performance, player->about.dwPChannel);
		engine = path ? engine_of(path->port) : to ? to->engine : NULL;
		if (!engine || !instrument_of(instrument))
			result = DMUS_S_PARTIALDOWNLOAD;
		else if (!there)
			engine_unload(engine, patch_of(&player->about), instrument_of(instrument));
		else if (!engine_download(engine, instrument_of(instrument), patch_of(&player->about)))
			result = DMUS_S_PARTIALDOWNLOAD;
		LeaveCriticalSection(&performance->lock);
		IDirectMusicInstrument_Release(instrument);
	}
	return result;
}

static void send_control(state *state, DWORD track, MUSIC_TIME time, DWORD channel, BYTE number, BYTE value)
{
	DMUS_MIDI_PMSG *const message = track_message(state, DMUS_PMSGT_MIDI, sizeof *message, track, time, channel);
	if (!message)
		return;
	message->bStatus = 0xb0;
	message->bByte1 = number;
	message->bByte2 = value;
	if (FAILED(send_message(state->performance, (DMUS_PMSG *)message)))
		drop_message((DMUS_PMSG *)message);
}

void send_band(const band *self, state *state, DWORD track, MUSIC_TIME time)
{
	DWORD index;
	for (index = 0; index < self->count; ++index) {
		const DMUS_IO_INSTRUMENT *const about = &self->players[index].about;
		if (about->dwFlags & (DMUS_IO_INST_PATCH | DMUS_IO_INST_ASSIGN_PATCH)) {
			DMUS_PATCH_PMSG *const message = track_message(state, DMUS_PMSGT_PATCH, sizeof *message, track, time, about->dwPChannel);
			const DWORD patch = patch_of(about);
			if (!message)
				return;
			message->byInstrument = patch & 0x7f;
			message->byMSB = patch >> 16 & 0x7f;
			message->byLSB = patch >> 8 & 0x7f;
			if (FAILED(send_message(state->performance, (DMUS_PMSG *)message)))
				drop_message((DMUS_PMSG *)message);
		}
		if (about->dwFlags & DMUS_IO_INST_TRANSPOSE) {
			DMUS_TRANSPOSE_PMSG *const message = track_message(state, DMUS_PMSGT_TRANSPOSE, sizeof *message, track, time, about->dwPChannel);
			if (!message)
				return;
			message->nTranspose = about->nTranspose;
			if (FAILED(send_message(state->performance, (DMUS_PMSG *)message)))
				drop_message((DMUS_PMSG *)message);
		}
		if (about->dwFlags & DMUS_IO_INST_VOLUME)
			send_control(state, track, time, about->dwPChannel, 7, about->bVolume);
		if (about->dwFlags & DMUS_IO_INST_PAN)
			send_control(state, track, time, about->dwPChannel, 10, about->bPan);
		if (about->dwFlags & DMUS_IO_INST_PITCHBENDRANGE) {
			send_control(state, track, time, about->dwPChannel, 101, 0);
			send_control(state, track, time, about->dwPChannel, 100, 0);
			send_control(state, track, time, about->dwPChannel, 6, (BYTE)about->nPitchBendRange);
		}
	}
}

/* ---- the track of bands ---- */

static HRESULT load_bands(thing *thing, const chunk *whole, IDirectMusicLoader *loader)
{
	track *const self = (track *)thing;
	chunk list, one, part;
	DWORD at = 0;
	if (whole->type != DMUS_FOURCC_BANDTRACK_FORM)
		return DMUS_E_INVALID_BAND;
	clear_items(self);
	if (find_chunk(whole, DMUS_FOURCC_BANDTRACK_CHUNK, 0, &part)) {
		DMUS_IO_BAND_TRACK_HEADER header;
		read_struct(&part, &header, sizeof header);
		self->automatic = header.bAutoDownload;
	}
	if (!find_chunk(whole, FOURCC_LIST, DMUS_FOURCC_BANDS_LIST, &list))
		return S_OK;
	while (next_chunk(&list, &at, &one)) {
		band_item item = {0};
		if (one.type != DMUS_FOURCC_BAND_LIST)
			continue;
		if (find_chunk(&one, DMUS_FOURCC_BANDITEM_CHUNK2, 0, &part)) {
			DMUS_IO_BAND_ITEM_HEADER2 header;
			read_struct(&part, &header, sizeof header);
			item.time = header.lBandTimeLogical;
			item.physical = header.lBandTimePhysical - header.lBandTimeLogical;
		} else if (find_chunk(&one, DMUS_FOURCC_BANDITEM_CHUNK, 0, &part)) {
			read_struct(&part, &item.time, sizeof item.time);
		}
		if (find_chunk(&one, FOURCC_RIFF, DMUS_FOURCC_BAND_FORM, &part) && (item.band = read_band(&part, loader)))
			put_item(self, &item);
	}
	return S_OK;
}

static void play_band(track *self, const void *from, MUSIC_TIME at, const playing *how)
{
	const band_item *const item = from;
	if (self->automatic || how->performance->auto_download)
		download_band(item->band, how->performance, how->state->path, TRUE);
	/* A little ahead of the notes of the same tick, which are to sound with it. */
	send_band(item->band, how->state, how->id, max(how->offset + at + item->physical - (at ? 1 : 0), how->state->start));
}

static HRESULT get_band(track *self, REFGUID type, MUSIC_TIME time, MUSIC_TIME *next, void *param)
{
	const band_item *const item = item_at(self, time, next);
	DMUS_BAND_PARAM *const out = param;
	if (!same(type, &GUID_BandParam))
		return DMUS_E_GET_UNSUPPORTED;
	if (!out)
		return E_POINTER;
	if (!item)
		return DMUS_E_NOT_FOUND;
	out->mtTimePhysical = item->time + item->physical - time;
	out->pBand = (IDirectMusicBand *)item->band;
	thing_reference(&item->band->thing);
	return S_OK;
}
