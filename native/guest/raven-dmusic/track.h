/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: what the kinds of tracks share: a track is a row of items in the order of their times. */
#pragma once

#include "play.h"

typedef struct track track;

/* What a track plays for. */
typedef struct {
	performance *performance;
	state *state;
	DWORD id;
	MUSIC_TIME offset;
} playing;

/* An item starts with its time in the segment. */
typedef struct {
	kind kind;
	DWORD size;
	/* An item goes on until the next one, so that a start in the middle plays the one before. */
	BOOL lasting;
	/* Played only in a segment that the others follow. */
	BOOL leading;
	void (*play)(track *self, const void *item, MUSIC_TIME at, const playing *how);
	/* What plays a whole part of the segment instead, with memory of its own for each state. */
	SIZE_T memory;
	void (*run)(track *self, void *memory, MUSIC_TIME from, MUSIC_TIME to, DWORD flags, const playing *how);
	/* The parameters that it knows, ended by NULL. */
	const GUID *const *params;
	HRESULT (*get)(track *self, REFGUID type, MUSIC_TIME time, MUSIC_TIME *next, void *param);
	HRESULT (*set)(track *self, REFGUID type, MUSIC_TIME time, void *param);
	/* References that an item holds; NULL for none. */
	BOOL (*keep)(void *item);
	void (*drop)(void *item);
} track_kind;

struct track {
	thing thing;
	const track_kind *type;
	BYTE *items;
	DWORD count;
	/* A program has switched it off. */
	BOOL off, automatic;
	/* The scale of a chord track. */
	DWORD scale;
};

/* An item of a track of notes. */
typedef struct {
	MUSIC_TIME time, duration;
	DWORD channel;
	/* 0 for a curve. */
	BYTE status, first, second;
	DMUS_IO_CURVE_ITEM curve;
} sequence_item;

void *item_of(const track *self, DWORD index);
/* The last item that begins no later than a time, or else NULL; `*next` is how long until the one after it, 0 for none. */
void *item_at(const track *self, MUSIC_TIME time, MUSIC_TIME *next);
HRESULT put_item(track *self, const void *item);
void clear_items(track *self);
/* Reads the items of a chunk that says how large each one is. */
HRESULT load_items(track *self, const chunk *from);
/* Whether a channel of the segment sounds at a time, and as which one. */
BOOL place_channel(const playing *how, MUSIC_TIME at, DWORD *channel);

extern const track_kind sequence_kind, tempo_kind, signature_kind, exclusive_kind, band_kind, wave_kind, chord_kind, command_kind, mute_kind, marker_kind,
	lyric_kind, trigger_kind, style_kind;
