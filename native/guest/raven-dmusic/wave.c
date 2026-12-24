/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: waves, and the track that plays them. */
#include "track.h"

/* ---- the wave ---- */

static IUnknownVtbl wave_table = {IDENTITY(IUnknown)};

static HRESULT set_wave(wave *self, const chunk *whole)
{
	sound *const read = whole->type == mmioFOURCC('W', 'A', 'V', 'E') ? read_sound(whole) : NULL;
	if (!read)
		return DMUS_E_BADWAVE;
	drop_sound(self->sound);
	self->sound = read;
	self->lasts = (REFERENCE_TIME)read->frames * SECOND / read->rate;
	return S_OK;
}

static HRESULT load_wave_object(thing *self, const chunk *whole, IDirectMusicLoader *loader)
{
	(void)loader;
	return set_wave((wave *)self, whole);
}

static void destroy_wave(thing *self) { drop_sound(((wave *)self)->sound); }

/* The interface of a wave that dswave.dll has, which no header declares; programs only pass it on. */
static const IID IID_wave = {0xce20ee3c, 0x20fd, 0x4920, {0x8c, 0x4c, 0xd6, 0xe7, 0xd5, 0x9c, 0x68, 0x9e}};
static const IID *const wave_faces[] = {&IID_IUnknown, &IID_wave, NULL};
static const kind wave_object = {&CLSID_DirectSoundWave, wave_faces, load_wave_object, destroy_wave, NULL};

static wave *make_wave(void) { return new_thing(sizeof(wave), &wave_object, &wave_table); }
HRESULT new_wave(REFIID iid, void **out) { return hand_out(make_wave(), iid, out); }
wave *wave_of(IUnknown *face) { return known(face, &wave_object); }

wave *read_wave(const chunk *whole)
{
	wave *const made = make_wave();
	if (!made || SUCCEEDED(set_wave(made, whole)))
		return made;
	thing_release(&made->thing);
	return NULL;
}

HRESULT load_wave(segment *self, const chunk *whole)
{
	wave_item item = {.wave = read_wave(whole)};
	IDirectMusicTrack *track;
	if (!item.wave)
		return DMUS_E_BADWAVE;
	if (!(track = make_track(&CLSID_DirectMusicWaveTrack))) {
		thing_release(&item.wave->thing);
		return E_OUTOFMEMORY;
	}
	self->lasts = max(item.wave->lasts, 1);
	/* The length in music is that at 120 beats a minute, 1536 ticks a second. */
	self->length = (MUSIC_TIME)min(max((self->lasts * 2 * DMUS_PPQ + SECOND - 1) / SECOND, 1LL), 0x3fffffffLL);
	add_item(track, &item);
	add_track(self, track, 1, DMUS_TRACKCONFIG_DEFAULT);
	IDirectMusicTrack_Release(track);
	return S_OK;
}

/* ---- the track of waves ---- */

/* 65536 units are a hundredth of a decibel in a file of waves; a message counts whole ones. */
static HRESULT load_waves(thing *thing, const chunk *whole, IDirectMusicLoader *loader)
{
	track *const self = (track *)thing;
	DMUS_IO_WAVE_TRACK_HEADER header = {0};
	chunk part, list, items, one;
	DWORD at = 0;
	HRESULT result = S_OK;
	if (whole->type != DMUS_FOURCC_WAVETRACK_LIST)
		return DMUS_E_CHUNKNOTFOUND;
	clear_items(self);
	if (find_chunk(whole, DMUS_FOURCC_WAVETRACK_CHUNK, 0, &part))
		read_struct(&part, &header, sizeof header);
	while (next_chunk(whole, &at, &list)) {
		DMUS_IO_WAVE_PART_HEADER about = {0};
		DWORD inside = 0;
		if (list.type != DMUS_FOURCC_WAVEPART_LIST || !find_chunk(&list, DMUS_FOURCC_WAVEPART_CHUNK, 0, &part))
			continue;
		read_struct(&part, &about, sizeof about);
		if (!find_chunk(&list, FOURCC_LIST, DMUS_FOURCC_WAVEITEM_LIST, &items))
			continue;
		while (next_chunk(&items, &inside, &one)) {
			DMUS_IO_WAVE_ITEM_HEADER entry;
			wave_item item = {0};
			IUnknown *face = NULL;
			if (one.type != DMUS_FOURCC_WAVE_LIST || !find_chunk(&one, DMUS_FOURCC_WAVEITEM_CHUNK, 0, &part))
				continue;
			read_struct(&part, &entry, sizeof entry);
			if (find_chunk(&one, FOURCC_LIST, DMUS_FOURCC_REF_LIST, &part))
				load_reference(&part, loader, &IID_IUnknown, (void **)&face);
			if (!(item.wave = wave_of(face))) {
				if (face)
					IUnknown_Release(face);
				result = DMUS_S_PARTIALLOAD;
				continue;
			}
			/* Where time counts in music, the place of a wave is in ticks. */
			item.time = entry.mtLogicalTime;
			item.at = entry.rtTime;
			item.from = entry.rtStartOffset;
			item.lasts = entry.rtDuration;
			item.volume = header.lVolume + about.lVolume + entry.lVolume;
			item.pitch = entry.lPitch;
			item.channel = about.dwPChannel;
			item.flags = entry.dwFlags;
			put_item(self, &item);
		}
	}
	return result;
}

static void play_wave(track *self, const void *from, MUSIC_TIME at, const playing *how)
{
	const wave_item *const item = from;
	DWORD channel = item->channel;
	DMUS_WAVE_PMSG *message;
	(void)self;
	if (!place_channel(how, at, &channel) || !(message = track_message(how->state, DMUS_PMSGT_WAVE, sizeof *message, how->id, how->offset + at, channel)))
		return;
	if (how->state->segment->lasts) {
		message->rtTime = how->state->clock + (item->at ? item->at : at * how->state->segment->lasts / max(how->state->segment->length, 1));
		message->dwFlags = DMUS_PMSGF_REFTIME | DMUS_PMSGF_LOCKTOREFTIME;
	}
	message->rtStartOffset = item->from;
	message->rtDuration = item->lasts;
	message->lVolume = item->volume;
	message->lPitch = item->pitch;
	message->punkUser = (IUnknown *)item->wave;
	thing_reference(&item->wave->thing);
	if (FAILED(send_message(how->performance, (DMUS_PMSG *)message)))
		drop_message((DMUS_PMSG *)message);
}

/* The port gets a wave with the message that plays it, so that nothing is left to bring there. */
static HRESULT set_waves(track *self, REFGUID type, MUSIC_TIME time, void *param)
{
	(void)self, (void)type, (void)time;
	return param ? S_OK : E_POINTER;
}

static BOOL keep_wave(void *item)
{
	thing_reference(&((wave_item *)item)->wave->thing);
	return TRUE;
}

static void drop_wave(void *item) { thing_release(&((wave_item *)item)->wave->thing); }

static const GUID *const wave_params[] = {&GUID_Download, &GUID_Unload, &GUID_DownloadToAudioPath, &GUID_UnloadFromAudioPath, NULL};
const track_kind wave_kind = {.kind = {.identity = &CLSID_DirectMusicWaveTrack, .load = load_waves}, .size = sizeof(wave_item), .play = play_wave,
	.params = wave_params, .set = set_waves, .keep = keep_wave, .drop = drop_wave};
