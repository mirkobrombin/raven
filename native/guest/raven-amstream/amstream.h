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
HRESULT make_hub(IUnknown *outer, REFIID iid, void **out);
hub *hub_of_face(IMediaStreamFilter *face);
HRESULT add_channel(hub *self, channel *added);
channel *find_channel(hub *self, REFGUID purpose);
/* The time of the media at the filter, in units of 100 ns; S_FALSE while no clock runs. */
HRESULT hub_time(hub *self, STREAM_TIME *out);

/* channel.c */
void begin_channel(channel *self, const channel_class *class, REFGUID purpose, STREAM_TYPE type);
ULONG reference_channel(channel *self);
ULONG release_channel(channel *self);
HRESULT query_channel(channel *self, REFIID iid, void **out);
/* The channel behind a stream made here; NULL for one of the program. Nothing is counted. */
channel *own_channel(IUnknown *stream);
HRESULT channel_film(channel *self, IMultiMediaStream **out);
HRESULT channel_about(channel *self, MSPID *purpose, STREAM_TYPE *type);
HRESULT channel_end(channel *self);

void begin_sample(sample *self, void *table, channel *owner, void (*destroy)(sample *self));
ULONG reference_sample(sample *self);
ULONG release_sample(sample *self);
HRESULT sample_times(sample *self, STREAM_TIME *start, STREAM_TIME *end, STREAM_TIME *now);
HRESULT update_sample(sample *self, DWORD flags, HANDLE event, PAPCFUNC call, DWORD_PTR context);
HRESULT sample_status(sample *self, DWORD flags, DWORD timeout);
/* Ends the wait of a sample; the hub's list is locked. */
void complete_sample(sample *self, HRESULT status);

/* picture.c, sound.c, film.c */
/* The program's IDirectDraw may be NULL. */
HRESULT make_picture_channel(IUnknown *directdraw, REFGUID purpose, STREAM_TYPE type, channel **out);
HRESULT make_sound_channel(REFGUID purpose, STREAM_TYPE type, channel **out);
HRESULT make_audio_data(REFIID iid, void **out);
HRESULT make_film(REFIID iid, void **out);

/* The first methods of the interface of a stream, which all kinds have in common. */
#define CHANNEL_FACE(object, iface, member) \
static inline object *of_##member(iface *self) { return CONTAINING_RECORD(self, object, member); } \
static HRESULT WINAPI member##_query(iface *self, REFIID iid, void **out) { return query_channel(&of_##member(self)->channel, iid, out); } \
static ULONG WINAPI member##_reference(iface *self) { return reference_channel(&of_##member(self)->channel); } \
static ULONG WINAPI member##_release(iface *self) { return release_channel(&of_##member(self)->channel); } \
static HRESULT WINAPI member##_film(iface *self, IMultiMediaStream **out) { return channel_film(&of_##member(self)->channel, out); } \
static HRESULT WINAPI member##_about(iface *self, MSPID *purpose, STREAM_TYPE *type) { return channel_about(&of_##member(self)->channel, purpose, type); } \
static HRESULT WINAPI member##_same(iface *self, IMediaStream *other, DWORD flags) { return (void)self, (void)other, (void)flags, E_NOTIMPL; } \
static HRESULT WINAPI member##_allocate(iface *self, DWORD flags, IStreamSample **out) \
{ \
	return !out ? E_POINTER : of_##member(self)->channel.class->make_sample(&of_##member(self)->channel, flags, out); \
} \
static HRESULT WINAPI member##_share(iface *self, IStreamSample *sample, DWORD flags, IStreamSample **out) \
{ \
	return (void)self, (void)sample, (void)flags, (void)out, E_NOTIMPL; \
} \
static HRESULT WINAPI member##_end(iface *self, DWORD flags) { return (void)flags, channel_end(&of_##member(self)->channel); }

/* The same for the interface of a sample, whose object starts with its `sample`. */
#define SAMPLE_FACE(iface, member) \
static HRESULT WINAPI member##_query(iface *self, REFIID iid, void **out) \
{ \
	if (!out) \
		return E_POINTER; \
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IStreamSample) || same(iid, &IID_##iface) ? self : NULL; \
	return *out ? reference_sample((sample *)self), S_OK : E_NOINTERFACE; \
} \
static ULONG WINAPI member##_reference(iface *self) { return reference_sample((sample *)self); } \
static ULONG WINAPI member##_release(iface *self) { return release_sample((sample *)self); } \
static HRESULT WINAPI member##_stream(iface *self, IMediaStream **out) \
{ \
	return out ? query_channel(((sample *)self)->channel, &IID_IMediaStream, (void **)out) : E_POINTER; \
} \
static HRESULT WINAPI member##_times(iface *self, STREAM_TIME *start, STREAM_TIME *end, STREAM_TIME *now) \
{ \
	return sample_times((sample *)self, start, end, now); \
} \
static HRESULT WINAPI member##_set_times(iface *self, const STREAM_TIME *start, const STREAM_TIME *end) \
{ \
	if (start) \
		((sample *)self)->start = *start; \
	if (end) \
		((sample *)self)->end = *end; \
	return S_OK; \
} \
static HRESULT WINAPI member##_update(iface *self, DWORD flags, HANDLE event, PAPCFUNC call, UPDATE_CONTEXT context) \
{ \
	return update_sample((sample *)self, flags, event, call, context); \
} \
static HRESULT WINAPI member##_status(iface *self, DWORD flags, DWORD timeout) { return sample_status((sample *)self, flags, timeout); }

/* The headers of Windows and of others differ in this type on 64 bits. */
#define UPDATE_CONTEXT DWORD
