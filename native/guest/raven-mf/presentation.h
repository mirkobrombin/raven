/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: a full topology made ready to play, and how samples go through it. Only the thread of the session calls these. */
#pragma once

#include "mailbox.h"
#include <mftransform.h>

/* A media source of the topology. */
typedef struct {
	IMFMediaSource *source;
	IMFPresentationDescriptor *descriptor;
	listener *ears;
	/* It has done what it was last told. */
	BOOL ready;
} origin;

typedef struct element element;

/* A node of the topology. */
struct element {
	MF_TOPOLOGY_TYPE kind;
	element *up, **down;
	DWORD down_count, up_output, input;
	listener *ears;
	/* How many samples it has asked for, and how many it has yet to be given. */
	UINT32 drawn, wanted;
	/* A stream of a source. It is live from the event that starts it on, and what comes before is from an earlier time. */
	origin *from;
	DWORD id;
	IMFMediaStream *stream;
	BOOL live, ended;
	IMFTransform *transform;
	/* The transform waits for input; it gives the rest it has; it has given it. */
	BOOL hungry, drains, dry;
	IMFMediaSink *sink;
	IMFStreamSink *stream_sink;
	IMFActivate *activate;
	/* The first element of its media sink; keeps running after the presentation; has done what it was last told; has shown everything. */
	BOOL leads, stays, ready, done;
};

typedef struct {
	IMFTopology *topology;
	TOPOID id;
	origin *origins;
	element *elements;
	DWORD origin_count, count;
	/* The sink's own time, when it offers one. */
	IMFPresentationTimeSource *time;
	mailbox *box;
	/* The first failure while samples went through. */
	HRESULT failure;
} presentation;

/* Binds the sinks that are yet to be activated, finds the types unless `resolved`, and begins to listen. The box must outlive it. */
HRESULT make_presentation(IMFTopology *topology, BOOL resolved, mailbox *box, presentation **out);
void free_presentation(presentation *self);

/* Empties it before a start elsewhere. */
void flush_presentation(presentation *self);
/* Takes the stream that a source announces. */
void attach_stream(presentation *self, origin *from, IUnknown *stream);
/* What the streams and sinks say while it runs. */
void handle_stream(presentation *self, element *stream, MediaEventType type, IMFMediaEvent *event);
void ask_for_sample(presentation *self, element *output);
/* Whether every output has shown its last sample. */
BOOL has_ended(const presentation *self);
