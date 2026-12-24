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
