/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven's amstream.dll: a film whose pictures go into surfaces of the program and whose sound into its buffers, over a graph of filters. */
#pragma once

#include "../raven-quartz/quartz.h"
#include <ddraw.h>
#include <mmstream.h>
#include <amstream.h>
#include <ddstream.h>
#include <austream.h>

typedef struct sample sample;
typedef struct channel channel;
typedef struct hub hub;

/* What a kind of stream does with the media that comes. */
typedef struct {
	BOOL (*accepts)(channel *self, const AM_MEDIA_TYPE *type);
	HRESULT (*offer)(channel *self, ULONG index, AM_MEDIA_TYPE *out);
	/* Puts media into the sample from `*used` on, and sets when it is shown. S_FALSE while the sample has room for more. */
	HRESULT (*fill)(channel *self, sample *to, IMediaSample *from, STREAM_TIME start, STREAM_TIME end, LONG *used);
	/* The media ends; S_FALSE when nothing of it is in the sample. */
	HRESULT (*finish)(sample *to);
	HRESULT (*make_sample)(channel *self, DWORD flags, IStreamSample **out);
	HRESULT (*query)(channel *self, REFIID iid, void **out);
	void (*destroy)(channel *self);
} channel_class;

/* A stream of the film. Its pin belongs to the hub, and samples that wait for media are in a list. */
struct channel {
	IAMMediaStream face;
	LONG references;
	const channel_class *class;
	GUID purpose;
	STREAM_TYPE type;
	/* Those of IAMMultiMediaStream::AddMediaStream. */
	DWORD flags;
	hub *hub;
	pin *pin;
	/* Not counted, as the film counts its streams. */
	IAMMultiMediaStream *film;
	sample *first;
	/* Whether all of the media has come. */
	BOOL ended;
};

/* What every sample of a stream has. */
struct sample {
	/* The program's interface: IDirectDrawStreamSample or IAudioStreamSample, whose first methods are those of IStreamSample. */
	void *table;
	LONG references;
	channel *channel;
	STREAM_TIME start, end;
	HRESULT status;
	/* Set once the sample is no longer waiting. */
	HANDLE done;
	HANDLE event, thread;
	PAPCFUNC call;
	DWORD_PTR context;
	BOOL again;
	/* How many bytes are in the sample while it waits for more. */
	LONG filled;
	sample *next;
	void (*destroy)(sample *self);
};

/* The filter at the end of the graph, with a pin for each stream. */
struct hub {
	filter filter;
	IMediaStreamFilter face;
	IAMFilterMiscFlags flags;
	pacer pace;
	IUnknown *seeking;
	channel *channels[8];
	ULONG count;
	/* The waiting samples of all streams; `changed` when there is a new one or the state is another. */
	CRITICAL_SECTION waiting;
	CONDITION_VARIABLE changed;
	/* Set while no stream has more to come. */
	HANDLE ended;
};

/* hub.c */
HRESULT make_hub(REFIID iid, void **out);
hub *hub_of_face(IMediaStreamFilter *face);
HRESULT add_channel(hub *self, channel *added);
channel *find_channel(hub *self, REFGUID purpose);
/* The time of the media at the filter, in units of 100 ns; S_FALSE while no clock runs. */
HRESULT hub_time(hub *self, STREAM_TIME *out);
