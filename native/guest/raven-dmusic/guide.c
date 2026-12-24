/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: the tracks that lead others: chords, commands, places to begin and to change at, and segments that a segment starts. */
#include "track.h"

/* ---- chords ---- */

typedef struct {
	MUSIC_TIME time;
	DMUS_CHORD_KEY chord;
} chord_item;

static HRESULT load_chords(thing *thing, const chunk *whole, IDirectMusicLoader *loader)
{
	track *const self = (track *)thing;
	chunk part;
	DWORD at = 0;
	(void)loader;
	if (whole->type != DMUS_FOURCC_CHORDTRACK_LIST)
		return DMUS_E_CHUNKNOTFOUND;
	clear_items(self);
	self->scale = 0;
	while (next_chunk(whole, &at, &part)) {
		DMUS_IO_CHORD header = {0};
		chord_item item = {0};
		DWORD sizes[3], index;
		const BYTE *data = part.data;
		if (part.name == DMUS_FOURCC_CHORDTRACKHEADER_CHUNK) {
			/* The root of the key is in the highest byte. */
			read_struct(&part, &self->scale, sizeof self->scale);
			continue;
		}
		if (part.name != DMUS_FOURCC_CHORDTRACKBODY_CHUNK || part.size < sizeof sizes)
			continue;
		memcpy(&sizes[0], data, sizeof(DWORD));
		if (sizes[0] > part.size - sizeof sizes)
			continue;
		memcpy(&header, data + sizeof(DWORD), min(sizes[0], (DWORD)sizeof header));
		data += sizeof(DWORD) + sizes[0];
		memcpy(&sizes[1], data, 2 * sizeof(DWORD));
		data += 2 * sizeof(DWORD);
		item.time = header.mtTime;
		memcpy(item.chord.wszName, header.wszName, sizeof item.chord.wszName);
		item.chord.wMeasure = header.wMeasure;
		item.chord.bBeat = header.bBeat;
		item.chord.bFlags = header.bFlags;
		item.chord.dwScale = self->scale & 0xffffff;
		item.chord.bKey = (BYTE)(self->scale >> 24);
		for (index = 0; index < min(sizes[1], (DWORD)DMUS_MAXSUBCHORD) && part.size - (DWORD)(data - part.data) >= sizes[2]; ++index) {
			memcpy(&item.chord.SubChordList[index], data, min(sizes[2], (DWORD)sizeof(DMUS_SUBCHORD)));
			data += sizes[2];
			++item.chord.bSubChordCount;
		}
		put_item(self, &item);
	}
	return S_OK;
}

static void play_chord(track *self, const void *item, MUSIC_TIME at, const playing *how)
{
	(void)self, (void)item;
	notify(how->performance, how->state, &GUID_NOTIFICATION_CHORD, DMUS_NOTIFICATION_CHORD, how->offset + at, 0, 0);
}

static HRESULT get_chord(track *self, REFGUID type, MUSIC_TIME time, MUSIC_TIME *next, void *param)
{
	const chord_item *const item = item_at(self, time, next);
	if (!same(type, &GUID_ChordParam))
		return DMUS_E_GET_UNSUPPORTED;
	if (!param)
		return E_POINTER;
	if (!item)
		return DMUS_E_NOT_FOUND;
	memcpy(param, &item->chord, sizeof item->chord);
	return S_OK;
}

static HRESULT set_chord(track *self, REFGUID type, MUSIC_TIME time, void *param)
{
	chord_item made = {.time = time}, *item;
	(void)type;
	if (!param)
		return E_POINTER;
	memcpy(&made.chord, param, sizeof made.chord);
	if ((item = item_at(self, time, NULL)) && item->time == time) {
		*item = made;
		return S_OK;
	}
	return put_item(self, &made);
}

static const GUID *const chord_params[] = {&GUID_ChordParam, NULL};
const track_kind chord_kind = {.kind = {.identity = &CLSID_DirectMusicChordTrack, .load = load_chords}, .size = sizeof(chord_item), .lasting = TRUE,
	.leading = TRUE, .play = play_chord, .params = chord_params, .get = get_chord, .set = set_chord};

/* ---- commands ---- */
