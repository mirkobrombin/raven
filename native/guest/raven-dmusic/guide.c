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

static HRESULT load_commands(thing *self, const chunk *whole, IDirectMusicLoader *loader)
{
	(void)loader;
	if (whole->name != DMUS_FOURCC_COMMANDTRACK_CHUNK)
		return DMUS_E_CHUNKNOTFOUND;
	clear_items((track *)self);
	return load_items((track *)self, whole);
}

static void play_command(track *self, const void *item, MUSIC_TIME at, const playing *how)
{
	const BYTE command = ((const DMUS_IO_COMMAND *)item)->bCommand;
	(void)self;
	notify(how->performance, how->state, &GUID_NOTIFICATION_COMMAND, command == DMUS_COMMANDT_GROOVE ? DMUS_NOTIFICATION_GROOVE :
		DMUS_NOTIFICATION_EMBELLISHMENT, how->offset + at, command, ((const DMUS_IO_COMMAND *)item)->bGrooveLevel);
}

static HRESULT get_command(track *self, REFGUID type, MUSIC_TIME time, MUSIC_TIME *next, void *param)
{
	const DMUS_IO_COMMAND *item = item_at(self, time, next);
	DMUS_COMMAND_PARAM_2 found = {0};
	if (!param)
		return E_POINTER;
	if (same(type, &GUID_CommandParamNext)) {
		const DWORD index = item ? (DWORD)((const BYTE *)item - self->items) / self->type->size + 1 : 0;
		item = index < self->count ? item_of(self, index) : NULL;
	}
	if (!item)
		return DMUS_E_NOT_FOUND;
	found.mtTime = item->mtTime - time;
	found.bCommand = item->bCommand;
	found.bGrooveLevel = item->bGrooveLevel;
	found.bGrooveRange = item->bGrooveRange;
	found.bRepeatMode = item->bRepeatMode;
	if (same(type, &GUID_CommandParam))
		memcpy(param, &found.bCommand, sizeof(DMUS_COMMAND_PARAM));
	else
		memcpy(param, &found, sizeof found);
	return S_OK;
}

static HRESULT set_command(track *self, REFGUID type, MUSIC_TIME time, void *param)
{
	DMUS_IO_COMMAND made = {.mtTime = time}, *item;
	DMUS_COMMAND_PARAM from;
	if (!param)
		return E_POINTER;
	if (same(type, &GUID_CommandParam))
		memcpy(&from, param, sizeof from);
	else
		memcpy(&from, &((const DMUS_COMMAND_PARAM_2 *)param)->bCommand, sizeof from);
	made.bCommand = from.bCommand;
	made.bGrooveLevel = from.bGrooveLevel;
	made.bGrooveRange = from.bGrooveRange;
	made.bRepeatMode = from.bRepeatMode;
	if ((item = item_at(self, time, NULL)) && item->mtTime == time) {
		*item = made;
		return S_OK;
	}
	return put_item(self, &made);
}

static const GUID *const command_params[] = {&GUID_CommandParam, &GUID_CommandParam2, &GUID_CommandParamNext, NULL};
const track_kind command_kind = {.kind = {.identity = &CLSID_DirectMusicCommandTrack, .load = load_commands}, .size = sizeof(DMUS_IO_COMMAND),
	.lasting = TRUE, .leading = TRUE, .play = play_command, .params = command_params, .get = get_command, .set = set_command};

/* ---- markers ---- */

typedef struct {
	MUSIC_TIME time;
	/* Where a segment may begin, or else where others may take over. */
	BOOL start;
} marker_item;

static void load_places(track *self, const chunk *whole, FOURCC name, BOOL start)
{
	const BYTE *items;
	DWORD step, count, index;
	chunk part;
	if (!find_chunk(whole, name, 0, &part))
		return;
	for (count = items_of(&part, &step, &items), index = 0; index < count && step >= sizeof(MUSIC_TIME); ++index) {
		marker_item item = {.start = start};
		memcpy(&item.time, items + index * step, sizeof item.time);
		put_item(self, &item);
	}
}

static HRESULT load_markers(thing *self, const chunk *whole, IDirectMusicLoader *loader)
{
	(void)loader;
	if (whole->type != DMUS_FOURCC_MARKERTRACK_LIST)
		return DMUS_E_CHUNKNOTFOUND;
	clear_items((track *)self);
	load_places((track *)self, whole, DMUS_FOURCC_VALIDSTART_CHUNK, TRUE);
	load_places((track *)self, whole, DMUS_FOURCC_PLAYMARKER_CHUNK, FALSE);
	return S_OK;
}

static HRESULT get_marker(track *self, REFGUID type, MUSIC_TIME time, MUSIC_TIME *next, void *param)
{
	const BOOL start = same(type, &GUID_Valid_Start_Time);
	DWORD index;
	(void)next;
	if (!param)
		return E_POINTER;
	for (index = 0; index < self->count; ++index) {
		const marker_item *const item = item_of(self, index);
		if (item->start != start || item->time < time)
			continue;
		*(MUSIC_TIME *)param = item->time - time;
		return S_OK;
	}
	return DMUS_E_NOT_FOUND;
}

static const GUID *const marker_params[] = {&GUID_Valid_Start_Time, &GUID_Play_Marker, NULL};
const track_kind marker_kind = {.kind = {.identity = &CLSID_DirectMusicMarkerTrack, .load = load_markers}, .size = sizeof(marker_item),
	.params = marker_params, .get = get_marker};

/* ---- segments within segments ---- */

typedef struct {
	MUSIC_TIME time;
	DWORD flags;
	IDirectMusicSegment *segment;
} trigger_item;

static HRESULT load_triggers(thing *thing, const chunk *whole, IDirectMusicLoader *loader)
{
	track *const self = (track *)thing;
	chunk list, one, part;
	DWORD at = 0;
	HRESULT result = S_OK;
	if (whole->type != DMUS_FOURCC_SEGTRACK_LIST || !find_chunk(whole, FOURCC_LIST, DMUS_FOURCC_SEGMENTS_LIST, &list))
		return DMUS_E_INVALID_SEGMENTTRIGGERTRACK;
	clear_items(self);
	while (next_chunk(&list, &at, &one)) {
		DMUS_IO_SEGMENT_ITEM_HEADER header;
		trigger_item item = {0};
		if (one.type != DMUS_FOURCC_SEGMENT_LIST || !find_chunk(&one, DMUS_FOURCC_SEGMENTITEM_CHUNK, 0, &part))
			continue;
		read_struct(&part, &header, sizeof header);
		item.time = header.lTimePhysical;
		item.flags = header.dwPlayFlags;
		/* A segment is named; a motif of a style is named within the style. */
		if (find_chunk(&one, FOURCC_LIST, DMUS_FOURCC_REF_LIST, &part)) {
			chunk name;
			IDirectMusicStyle *style;
			if (header.dwFlags & 1 && find_chunk(&one, DMUS_FOURCC_SEGMENTITEMNAME_CHUNK, 0, &name) &&
				SUCCEEDED(load_reference(&part, loader, &IID_IDirectMusicStyle, (void **)&style))) {
				WCHAR text[DMUS_MAX_NAME];
				read_text(&name, text, DMUS_MAX_NAME);
				IDirectMusicStyle_GetMotif(style, text, &item.segment);
				IDirectMusicStyle_Release(style);
			} else if (!(header.dwFlags & 1)) {
				load_reference(&part, loader, &IID_IDirectMusicSegment, (void **)&item.segment);
			}
		}
		if (item.segment)
			put_item(self, &item);
		else
			result = DMUS_S_PARTIALLOAD;
	}
	return result;
}

static void play_trigger(track *self, const void *from, MUSIC_TIME at, const playing *how)
{
	const trigger_item *const item = from;
	(void)self;
	IDirectMusicPerformance8_PlaySegmentEx((IDirectMusicPerformance8 *)how->performance, (IUnknown *)item->segment, NULL, NULL,
		(item->flags & ~(DMUS_SEGF_REFTIME | DMUS_SEGF_QUEUE)) | DMUS_SEGF_SECONDARY, how->offset + at, NULL, NULL, (IUnknown *)how->state->path);
}

static HRESULT set_triggers(track *self, REFGUID type, MUSIC_TIME time, void *param)
{
	DWORD index;
	/* What a segment needs, those that it starts need as well. */
	for (index = 0; index < self->count; ++index)
		IDirectMusicSegment_SetParam(((trigger_item *)item_of(self, index))->segment, type, ~0u, DMUS_SEG_ALLTRACKS, time, param);
	return S_OK;
}

static BOOL keep_trigger(void *item)
{
	IDirectMusicSegment_AddRef(((trigger_item *)item)->segment);
	return TRUE;
}

static void drop_trigger(void *item) { IDirectMusicSegment_Release(((trigger_item *)item)->segment); }

static const GUID *const trigger_params[] = {&GUID_Download, &GUID_Unload, &GUID_DownloadToAudioPath, &GUID_UnloadFromAudioPath, NULL};
const track_kind trigger_kind = {.kind = {.identity = &CLSID_DirectMusicSegmentTriggerTrack, .load = load_triggers}, .size = sizeof(trigger_item),
	.play = play_trigger, .params = trigger_params, .set = set_triggers, .keep = keep_trigger, .drop = drop_trigger};
