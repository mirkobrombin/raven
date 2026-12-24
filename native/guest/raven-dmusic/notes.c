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

static HRESULT load_tempo(thing *self, const chunk *whole, IDirectMusicLoader *loader)
{
	(void)loader;
	if (whole->name != DMUS_FOURCC_TEMPO_TRACK)
		return DMUS_E_CHUNKNOTFOUND;
	clear_items((track *)self);
	return load_items((track *)self, whole);
}

static void play_tempo(track *self, const void *item, MUSIC_TIME at, const playing *how)
{
	DMUS_TEMPO_PMSG *const message = track_message(how->state, DMUS_PMSGT_TEMPO, sizeof *message, how->id, how->offset + at, 0);
	(void)self;
	if (message)
		message->dblTempo = ((const DMUS_IO_TEMPO_ITEM *)item)->dblTempo;
	send_or_drop(how, message);
}

static HRESULT get_tempo(track *self, REFGUID type, MUSIC_TIME time, MUSIC_TIME *next, void *param)
{
	const DMUS_IO_TEMPO_ITEM *const item = item_at(self, time, next);
	DMUS_TEMPO_PARAM *const out = param;
	if (!same(type, &GUID_TempoParam))
		return DMUS_E_GET_UNSUPPORTED;
	if (!out)
		return E_POINTER;
	if (!item)
		return DMUS_E_NOT_FOUND;
	out->mtTime = item->lTime - time;
	out->dblTempo = item->dblTempo;
	return S_OK;
}

static HRESULT set_tempo_param(track *self, REFGUID type, MUSIC_TIME time, void *param)
{
	const DMUS_TEMPO_PARAM *const from = param;
	DMUS_IO_TEMPO_ITEM made = {.lTime = time}, *item;
	if (same(type, &GUID_DisableTempo) || same(type, &GUID_EnableTempo)) {
		self->off = same(type, &GUID_DisableTempo);
		return S_OK;
	}
	if (!from)
		return E_POINTER;
	made.dblTempo = from->dblTempo;
	if ((item = item_at(self, time, NULL)) && item->lTime == time) {
		item->dblTempo = from->dblTempo;
		return S_OK;
	}
	return put_item(self, &made);
}

static const GUID *const tempo_params[] = {&GUID_TempoParam, &GUID_DisableTempo, &GUID_EnableTempo, NULL};
const track_kind tempo_kind = {.kind = {.identity = &CLSID_DirectMusicTempoTrack, .load = load_tempo}, .size = sizeof(DMUS_IO_TEMPO_ITEM), .lasting = TRUE,
	.leading = TRUE, .play = play_tempo, .params = tempo_params, .get = get_tempo, .set = set_tempo_param};

/* ---- the time signature ---- */

static HRESULT load_signature(thing *self, const chunk *whole, IDirectMusicLoader *loader)
{
	chunk part = *whole;
	(void)loader;
	if (whole->type == DMUS_FOURCC_TIMESIGTRACK_LIST ? !find_chunk(whole, DMUS_FOURCC_TIMESIG_CHUNK, 0, &part) : whole->name != DMUS_FOURCC_TIMESIGNATURE_TRACK)
		return DMUS_E_CHUNKNOTFOUND;
	clear_items((track *)self);
	return load_items((track *)self, &part);
}

static void play_signature(track *self, const void *from, MUSIC_TIME at, const playing *how)
{
	const DMUS_IO_TIMESIGNATURE_ITEM *const item = from;
	DMUS_TIMESIG_PMSG *const message = track_message(how->state, DMUS_PMSGT_TIMESIG, sizeof *message, how->id, how->offset + at, 0);
	(void)self;
	if (message) {
		message->bBeatsPerMeasure = item->bBeatsPerMeasure;
		message->bBeat = item->bBeat;
		message->wGridsPerBeat = item->wGridsPerBeat;
	}
	send_or_drop(how, message);
}

static HRESULT get_signature(track *self, REFGUID type, MUSIC_TIME time, MUSIC_TIME *next, void *param)
{
	const DMUS_IO_TIMESIGNATURE_ITEM *const item = item_at(self, time, next);
	DMUS_TIMESIGNATURE *const out = param;
	if (!same(type, &GUID_TimeSignature))
		return DMUS_E_GET_UNSUPPORTED;
	if (!out)
		return E_POINTER;
	if (!item)
		return DMUS_E_NOT_FOUND;
	out->mtTime = item->lTime - time;
	out->bBeatsPerMeasure = item->bBeatsPerMeasure;
	out->bBeat = item->bBeat;
	out->wGridsPerBeat = item->wGridsPerBeat;
	return S_OK;
}

static HRESULT set_signature(track *self, REFGUID type, MUSIC_TIME time, void *param)
{
	const DMUS_TIMESIGNATURE *const from = param;
	DMUS_IO_TIMESIGNATURE_ITEM made = {.lTime = time}, *item;
	if (same(type, &GUID_DisableTimeSig) || same(type, &GUID_EnableTimeSig)) {
		self->off = same(type, &GUID_DisableTimeSig);
		return S_OK;
	}
	if (!from)
		return E_POINTER;
	made.bBeatsPerMeasure = from->bBeatsPerMeasure;
	made.bBeat = from->bBeat;
	made.wGridsPerBeat = from->wGridsPerBeat;
	if ((item = item_at(self, time, NULL)) && item->lTime == time) {
		*item = made;
		return S_OK;
	}
	return put_item(self, &made);
}

static const GUID *const signature_params[] = {&GUID_TimeSignature, &GUID_DisableTimeSig, &GUID_EnableTimeSig, NULL};
const track_kind signature_kind = {.kind = {.identity = &CLSID_DirectMusicTimeSigTrack, .load = load_signature}, .size = sizeof(DMUS_IO_TIMESIGNATURE_ITEM),
	.lasting = TRUE, .leading = TRUE, .play = play_signature, .params = signature_params, .get = get_signature, .set = set_signature};

/* ---- exclusive messages ---- */

typedef struct {
	MUSIC_TIME time;
	DWORD channel, size;
	BYTE *data;
} exclusive_item;

static HRESULT load_exclusive(thing *thing, const chunk *whole, IDirectMusicLoader *loader)
{
	track *const self = (track *)thing;
	DWORD at = 0;
	(void)loader;
	if (whole->name != DMUS_FOURCC_SYSEX_TRACK)
		return DMUS_E_CHUNKNOTFOUND;
	clear_items(self);
	while (whole->size - at >= sizeof(DMUS_IO_SYSEX_ITEM)) {
		DMUS_IO_SYSEX_ITEM header;
		exclusive_item item = {0};
		memcpy(&header, whole->data + at, sizeof header);
		at += sizeof header;
		if (header.dwSysExLength > whole->size - at || !(item.data = LocalAlloc(LMEM_FIXED, header.dwSysExLength + 1)))
			return DMUS_E_INVALIDCHUNK;
		memcpy(item.data, whole->data + at, header.dwSysExLength);
		at += header.dwSysExLength;
		item.time = header.mtTime;
		item.channel = header.dwPChannel;
		item.size = header.dwSysExLength;
		put_item(self, &item);
	}
	return S_OK;
}

static void play_exclusive(track *self, const void *from, MUSIC_TIME at, const playing *how)
{
	const exclusive_item *const item = from;
	DMUS_SYSEX_PMSG *const message = track_message(how->state, DMUS_PMSGT_SYSEX, sizeof *message + item->size, how->id, how->offset + at, item->channel);
	(void)self;
	if (message) {
		message->dwLen = item->size;
		memcpy(message->abData, item->data, item->size);
	}
	send_or_drop(how, message);
}

static BOOL keep_exclusive(void *from)
{
	exclusive_item *const item = from;
	const BYTE *const data = item->data;
	if (!(item->data = LocalAlloc(LMEM_FIXED, item->size + 1)))
		return FALSE;
	memcpy(item->data, data, item->size);
	return TRUE;
}

static void drop_exclusive(void *item) { LocalFree(((exclusive_item *)item)->data); }

const track_kind exclusive_kind = {.kind = {.identity = &CLSID_DirectMusicSysExTrack, .load = load_exclusive}, .size = sizeof(exclusive_item),
	.play = play_exclusive, .keep = keep_exclusive, .drop = drop_exclusive};

/* ---- words ---- */

typedef struct {
	MUSIC_TIME time;
	DWORD flags;
	WCHAR *text;
} lyric_item;

static HRESULT load_lyrics(thing *thing, const chunk *whole, IDirectMusicLoader *loader)
{
	track *const self = (track *)thing;
	chunk events, one, part;
	DWORD at = 0;
	(void)loader;
	if (whole->type != DMUS_FOURCC_LYRICSTRACK_LIST || !find_chunk(whole, FOURCC_LIST, DMUS_FOURCC_LYRICSTRACKEVENTS_LIST, &events))
		return DMUS_E_INVALID_LYRICSTRACK;
	clear_items(self);
	while (next_chunk(&events, &at, &one)) {
		struct { DWORD flags, timing; MUSIC_TIME logical, physical; } header;
		lyric_item item = {0};
		if (one.type != DMUS_FOURCC_LYRICSTRACKEVENT_LIST || !find_chunk(&one, DMUS_FOURCC_LYRICSTRACKEVENTHEADER_CHUNK, 0, &part))
			continue;
		read_struct(&part, &header, sizeof header);
		if (!find_chunk(&one, DMUS_FOURCC_LYRICSTRACKEVENTTEXT_CHUNK, 0, &part) || !(item.text = LocalAlloc(LPTR, part.size + sizeof(WCHAR) * 2)))
			continue;
		read_text(&part, item.text, part.size / sizeof(WCHAR) + 1);
		item.time = header.physical;
		item.flags = header.timing;
		put_item(self, &item);
	}
	return S_OK;
}

static void play_lyric(track *self, const void *from, MUSIC_TIME at, const playing *how)
{
	const lyric_item *const item = from;
	const DWORD size = (DWORD)(lstrlenW(item->text) + 1) * sizeof(WCHAR);
	DMUS_LYRIC_PMSG *const message = track_message(how->state, DMUS_PMSGT_LYRIC, sizeof *message + size, how->id, how->offset + at, 0);
	(void)self;
	if (message) {
		message->dwFlags |= item->flags & (DMUS_PMSGF_TOOL_IMMEDIATE | DMUS_PMSGF_TOOL_QUEUE | DMUS_PMSGF_TOOL_ATTIME);
		memcpy(message->wszString, item->text, size);
	}
	send_or_drop(how, message);
}

static BOOL keep_lyric(void *from)
{
	lyric_item *const item = from;
	const WCHAR *const text = item->text;
	if (!(item->text = LocalAlloc(LMEM_FIXED, ((SIZE_T)lstrlenW(text) + 1) * sizeof(WCHAR))))
		return FALSE;
	lstrcpyW(item->text, text);
	return TRUE;
}

static void drop_lyric(void *item) { LocalFree(((lyric_item *)item)->text); }

const track_kind lyric_kind = {.kind = {.identity = &CLSID_DirectMusicLyricsTrack, .load = load_lyrics}, .size = sizeof(lyric_item), .play = play_lyric,
	.keep = keep_lyric, .drop = drop_lyric};

/* ---- channels that are silent ---- */

static HRESULT load_mutes(thing *self, const chunk *whole, IDirectMusicLoader *loader)
{
	(void)loader;
	if (whole->name != DMUS_FOURCC_MUTE_CHUNK)
		return DMUS_E_CHUNKNOTFOUND;
	clear_items((track *)self);
	return load_items((track *)self, whole);
}

static HRESULT get_mute(track *self, REFGUID type, MUSIC_TIME time, MUSIC_TIME *next, void *param)
{
	DMUS_MUTE_PARAM *const out = param;
	DWORD index;
	(void)type;
	if (!out)
		return E_POINTER;
	/* The channel is what the caller asks about; one that no item names sounds as itself. */
	out->dwPChannelMap = out->dwPChannel;
	out->fMute = FALSE;
	for (index = 0; index < self->count; ++index) {
		const DMUS_IO_MUTE *const item = item_of(self, index);
		if (item->dwPChannel != out->dwPChannel)
			continue;
		if (item->mtTime > time) {
			if (next)
				*next = item->mtTime - time;
			break;
		}
		out->dwPChannelMap = item->dwPChannelMap;
		out->fMute = item->dwPChannelMap == 0xffffffff;
	}
	return S_OK;
}

static HRESULT set_mute(track *self, REFGUID type, MUSIC_TIME time, void *param)
{
	const DMUS_MUTE_PARAM *const from = param;
	DMUS_IO_MUTE item = {.mtTime = time};
	(void)type;
	if (!from)
		return E_POINTER;
	item.dwPChannel = from->dwPChannel;
	item.dwPChannelMap = from->fMute ? 0xffffffff : from->dwPChannelMap;
	return put_item(self, &item);
}

static const GUID *const mute_params[] = {&GUID_MuteParam, NULL};
const track_kind mute_kind = {.kind = {.identity = &CLSID_DirectMusicMuteTrack, .load = load_mutes}, .size = sizeof(DMUS_IO_MUTE), .params = mute_params,
	.get = get_mute, .set = set_mute};
