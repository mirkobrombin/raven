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
