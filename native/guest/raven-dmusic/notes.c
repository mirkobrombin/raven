/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: the tracks of notes, tempos, time signatures, exclusive messages, words and channels that are silent. */
#include "track.h"

static void send_or_drop(const playing *how, void *message)
{
	if (message && FAILED(send_message(how->performance, message)))
		drop_message(message);
}

/* ---- notes ---- */

static HRESULT load_sequence(thing *thing, const chunk *whole, IDirectMusicLoader *loader)
{
	track *const self = (track *)thing;
	const BYTE *items;
	DWORD step, count, index;
	chunk part;
	(void)loader;
	if (whole->name != DMUS_FOURCC_SEQ_TRACK)
		return DMUS_E_CHUNKNOTFOUND;
	clear_items(self);
	if (find_chunk(whole, DMUS_FOURCC_SEQ_LIST, 0, &part))
		for (count = items_of(&part, &step, &items), index = 0; index < count; ++index) {
			DMUS_IO_SEQ_ITEM from = {0};
			sequence_item item = {0};
			memcpy(&from, items + index * step, min(step, (DWORD)sizeof from));
			item.time = from.mtTime + from.nOffset;
			item.duration = from.mtDuration;
			item.channel = from.dwPChannel;
			item.status = from.bStatus;
			item.first = from.bByte1;
			item.second = from.bByte2;
			if (from.bStatus >= 0x80)
				put_item(self, &item);
		}
	if (find_chunk(whole, DMUS_FOURCC_CURVE_LIST, 0, &part))
		for (count = items_of(&part, &step, &items), index = 0; index < count; ++index) {
			sequence_item item = {0};
			memcpy(&item.curve, items + index * step, min(step, (DWORD)sizeof item.curve));
			item.time = item.curve.mtStart + item.curve.nOffset;
			item.channel = item.curve.dwPChannel;
			put_item(self, &item);
		}
	return S_OK;
}

static void play_sequence(track *self, const void *from, MUSIC_TIME at, const playing *how)
{
	const sequence_item *const item = from;
	const MUSIC_TIME time = how->offset + at;
	DWORD channel = item->channel;
	(void)self;
	if (!place_channel(how, at, &channel))
		return;
	if (!item->status) {
		DMUS_CURVE_PMSG *const curve = track_message(how->state, DMUS_PMSGT_CURVE, sizeof *curve, how->id, time, channel);
		if (!curve)
			return;
		curve->mtDuration = item->curve.mtDuration;
		curve->mtResetDuration = item->curve.mtResetDuration;
		curve->nStartValue = item->curve.nStartValue;
		curve->nEndValue = item->curve.nEndValue;
		curve->nResetValue = item->curve.nResetValue;
		curve->bType = item->curve.bType;
		curve->bCurveShape = item->curve.bCurveShape;
		curve->bCCData = item->curve.bCCData;
		curve->bFlags = item->curve.bFlags;
		send_or_drop(how, curve);
	} else if ((item->status & 0xf0) == 0x90) {
		DMUS_NOTE_PMSG *const note = track_message(how->state, DMUS_PMSGT_NOTE, sizeof *note, how->id, time, channel);
		if (!note)
			return;
		note->mtDuration = item->duration;
		note->wMusicValue = note->bMidiValue = item->first;
		note->bVelocity = item->second;
		note->bFlags = DMUS_NOTEF_NOTEON;
		note->bPlayModeFlags = DMUS_PLAYMODE_NONE;
		send_or_drop(how, note);
	} else {
		DMUS_MIDI_PMSG *const midi = track_message(how->state, DMUS_PMSGT_MIDI, sizeof *midi, how->id, time, channel);
		if (!midi)
			return;
		midi->bStatus = item->status & 0xf0;
		midi->bByte1 = item->first;
		midi->bByte2 = item->second;
		send_or_drop(how, midi);
	}
}

const track_kind sequence_kind = {.kind = {.identity = &CLSID_DirectMusicSeqTrack, .load = load_sequence}, .size = sizeof(sequence_item), .play = play_sequence};

/* ---- the tempo ---- */
