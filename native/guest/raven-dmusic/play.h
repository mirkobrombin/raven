/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: what the performance shares with the segments, tracks and bands that it plays. */
#pragma once

#include "music.h"

/* How long before a sound is heard its message has to be with the port, in reference time. */
#define LATENCY (SECOND / 10)
#define FOREVER 0x7fffffff

typedef struct performance performance;
typedef struct segment segment;
typedef struct state state;
typedef struct path path;
typedef struct band band;
typedef struct wave wave;

/* A message as the queue has it, around the part that programs see. */
typedef struct message {
	struct message *next;
	/* When the tool that it is stamped for gets it. */
	REFERENCE_TIME due;
	DWORD size;
	/* Whether its channel is already the one of its audio path. */
	BOOL placed;
	/* The time that a curve began at. */
	REFERENCE_TIME began;
	DMUS_PMSG public;
} message;

/* Where the messages of a channel of the performance go. */
typedef struct {
	IDirectMusicPort *port;
	engine *engine;
	DWORD group, number;
	int transpose;
} route;

typedef struct {
	DWORD number;
	/* The volume of the path that it belongs to. */
	LONG volume;
	route routes[16];
} route_block;

typedef struct {
	MUSIC_TIME music;
	REFERENCE_TIME time;
	double tempo;
	/* The track that set it. */
	DWORD track;
} tempo_change;

struct performance {
	thing thing;
	IDirectMusicGraph as_graph;
	CRITICAL_SECTION lock;
	IDirectMusic *music;
	IDirectSound *output;
	HWND window;
	BOOL ready, over;
	HANDLE thread, wake;
	/* Where messages go. */
	IDirectMusicPort **ports;
	DWORD port_count;
	route_block *blocks;
	DWORD block_count, next_block, next_track;
	path *usual;
	IDirectMusicGraph *graph;
	/* The messages under way, the next one first. */
	message *queue;
	tempo_change *tempos;
	DWORD tempo_count;
	/* What plays: a reference to each. */
	state **states;
	DWORD state_count;
	BOOL sounding;
	/* The notifications that wait for the program, the oldest first. */
	message *notes;
	HANDLE notify;
	GUID *types;
	DWORD type_count;
	DWORD prepare, bumper;
	REFERENCE_TIME adjusted;
	float master_tempo;
	LONG master_volume;
	char master_groove;
	BOOL auto_download;
};

typedef struct {
	IDirectMusicTrack *track;
	DWORD group, flags, priority;
} track_entry;

struct segment {
	thing thing;
	MUSIC_TIME length, start, loop_start, loop_end;
	DWORD repeats, resolution, flags;
	/* The length in time instead of music, for a segment made of a wave; 0 for the others. */
	REFERENCE_TIME lasts;
	track_entry *tracks;
	DWORD count;
	IDirectMusicGraph *graph;
	IUnknown *config;
	GUID *types;
	DWORD type_count;
};

typedef struct {
	IDirectMusicTrack *track;
	void *data;
	DWORD id, flags;
} track_state;

struct state {
	thing thing;
	/* Not a reference: the performance ends its states before it goes. */
	performance *performance;
	segment *segment;
	path *path;
	/* The state that has to end before this one begins. */
	state *after;
	/* The time of the performance at which it begins, and the part of the segment it begins with. */
	MUSIC_TIME start, seek;
	/* The time of the performance at the beginning of the segment, in the repetition that is made now, and what of it is made next. */
	MUSIC_TIME offset, next;
	REFERENCE_TIME clock;
	/* When it ends, once that is known. */
	MUSIC_TIME end;
	DWORD left, repeated, flags;
	BOOL primary, control, begun, over, dirty;
	track_state *tracks;
	DWORD count;
};

struct path {
	thing thing;
	performance *performance;
	IDirectMusicPort *port;
	IDirectMusicGraph *graph;
	/* The first of its blocks of 16 channels in the performance. */
	DWORD first, blocks;
	/* Whether it keeps the performance, as all but the one that the performance makes for itself do. */
	BOOL active, holds;
};

/* ---- the performance, performance.c ---- */

extern const kind performance_kind;
IDirectMusicPerformance *face_of(performance *self);
/* The route of a channel; NULL for none. The lock is held. */
route *route_of(performance *self, DWORD channel);
BOOL add_block(performance *self, DWORD number, IDirectMusicPort *port, DWORD group);
void remove_routes(performance *self, IDirectMusicPort *port);

/* Sets the loudness of the ports, from the volume of the performance and those of the paths, over some seconds. */
void apply_volumes(performance *self, float seconds);

/* ---- the messages, queue.c ---- */

message *of_message(DMUS_PMSG *public);
HRESULT new_message(DWORD size, DMUS_PMSG **out);
HRESULT copy_message(const DMUS_PMSG *from, DMUS_PMSG **out);
void drop_message(DMUS_PMSG *message);
void drop_messages(message **list);
HRESULT send_message(performance *self, DMUS_PMSG *message);
/* Leads a message to the next tool on its way, the last of which is the output. */
HRESULT stamp_message(performance *self, DMUS_PMSG *message);
/* Takes the messages of a state back that would come after a time, and ends the notes that sound. The lock is held. */
void flush_state(performance *self, const state *state, MUSIC_TIME after);
/* Gives the messages to the tools whose time has come. */
void deliver_due(performance *self);
/* Fills a new message for a track. */
void *track_message(state *state, DWORD type, DWORD size, DWORD track, MUSIC_TIME time, DWORD channel);

REFERENCE_TIME to_reference(performance *self, MUSIC_TIME time);
MUSIC_TIME to_music(performance *self, REFERENCE_TIME time);
double tempo_at(const performance *self, MUSIC_TIME time, MUSIC_TIME *next);
HRESULT set_tempo(performance *self, MUSIC_TIME time, double tempo, DWORD track);

/* Tells the program about something at a time, when it wants to know. */
void notify(performance *self, state *state, REFGUID type, DWORD option, MUSIC_TIME time, DWORD first, DWORD second);
BOOL has_type(const GUID *types, DWORD count, REFGUID type);
HRESULT add_type(GUID **types, DWORD *count, REFGUID type);
HRESULT remove_type(GUID *types, DWORD *count, REFGUID type);

/* ---- the states, state.c ---- */
