/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: what the parts of the filter graph share. */
#pragma once

#include "quartz.h"

typedef struct {
	IBaseFilter *filter;
	WCHAR name[MAX_FILTER_NAME];
} member;

typedef struct notice {
	struct notice *next;
	LONG code;
	LONG_PTR first, second;
} notice;

typedef struct {
	IUnknown inner;
	IFilterGraph2 face;
	IMediaFilter whole;
	IMediaControl control;
	IMediaEventEx events;
	IMediaEventSink sink;
	IMediaSeeking seeking;
	seconds position;
	IVideoWindow window;
	IBasicVideo2 picture;
	IBasicAudio sound;
	IGraphVersion version;
	IObjectWithSite sited;
	IUnknown *outer, *site;
	LONG references;
	/* Held over whatever changes the filters or their state. */
	CRITICAL_SECTION lock;
	member *members;
	ULONG count, changes, named;
	/* The clock, and whether the program chose it, which may be to have none. */
	IReferenceClock *clock;
	BOOL clock_chosen;
	volatile LONG state, aborted;
	/* The time of the clock that the stream started at; how far it had come when it was held; and where in the media it starts. */
	REFERENCE_TIME started, elapsed;
	LONGLONG from;
	double rate;
	/* How many renderers have shown everything, of how many. */
	LONG complete, renderers;
	/* Set once the media ended or was given up, with the event that says so. */
	HANDLE over;
	LONG outcome;
	CRITICAL_SECTION event_lock;
	HANDLE event;
	notice *first, *last;
	HWND listener;
	LONG message, silent;
	LONG_PTR context;
	BOOL completes_itself;
} graph;

HRESULT query_graph(graph *self, REFIID iid, void **out);
ULONG reference_graph(graph *self);
ULONG release_graph(graph *self);
/* An interface of the first filter that has it. */
HRESULT find_part(graph *self, REFIID iid, void **out);

/* ---- the filters ---- */

typedef HRESULT each_filter(graph *self, IBaseFilter *filter, void *context);
/* Goes through the filters, those that show the media first and the ones that read it last, until one fails. */
HRESULT for_filters(graph *self, each_filter *act, void *context);
/* Filters whose class programs and their installers have registered, best first; S_FALSE after the last. */
HRESULT registered_filter(const AM_MEDIA_TYPE *type, ULONG index, CLSID *out);
void remove_all(graph *self);

/* ---- running ---- */

HRESULT change_state(graph *self, FILTER_STATE wanted);
void set_clock(graph *self, IReferenceClock *clock, BOOL chosen);
void drop_events(graph *self);
/* The media starts over: the end that was told no longer counts. */
void forget_end(graph *self);
/* Waits up to a time for the filters to finish their change of state. */
HRESULT settle(graph *self, DWORD timeout);
/* How far the media has come. */
LONGLONG position_now(graph *self);
/* Waits for a handle and answers the messages that other threads send meanwhile. */
DWORD wait_answering(HANDLE handle, DWORD timeout);

void set_builder_tables(graph *self);
void set_control_tables(graph *self);
void set_seeking_tables(graph *self);
void set_event_tables(graph *self);
void set_forward_tables(graph *self);
