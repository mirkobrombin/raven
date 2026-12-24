/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: a media sink with one stream, whose interfaces are the same whatever it does with the samples. */
#pragma once

#include "mf.h"

typedef struct single_sink single_sink;

/* What the sink does; the owner is what it does it with. Those marked so may be NULL. */
typedef struct {
	/* Interfaces and services beyond the common ones; may be NULL. An interface found holds a reference to the sink. */
	HRESULT (*query)(void *owner, REFIID iid, void **out);
	HRESULT (*service)(void *owner, REFGUID service, REFIID iid, void **out);
	HRESULT (*major)(void *owner, GUID *out);
	DWORD type_count;
	HRESULT (*type)(void *owner, DWORD index, IMFMediaType **out);
	HRESULT (*supports)(void *owner, IMFMediaType *type);
	HRESULT (*set_type)(void *owner, IMFMediaType *type);
	HRESULT (*add)(void *owner, IMFSample *sample);
	HRESULT (*mark)(void *owner, BOOL ends, const PROPVARIANT *context);
	HRESULT (*flush)(void *owner);
	HRESULT (*preroll)(void *owner);
	void (*set_clock)(void *owner, IMFPresentationClock *clock);
	HRESULT (*start)(void *owner, MFTIME moment, LONGLONG offset);
	HRESULT (*stop)(void *owner, MFTIME moment);
	HRESULT (*pause)(void *owner, MFTIME moment);
	HRESULT (*restart)(void *owner, MFTIME moment);
	HRESULT (*rate)(void *owner, MFTIME moment, float rate);
	/* At the shutdown, once, and with the last reference. The events of the stream are there until the latter. */
	void (*end)(void *owner);
	void (*free)(void *owner);
} sink_operations;

/* A sink without an owner, whose last release then frees only itself. */
HRESULT make_sink(const sink_operations *operations, DWORD traits, single_sink **out);
void own_sink(single_sink *self, void *owner);
IMFMediaSink *face_of_sink(single_sink *self);
IMFMediaEventQueue *events_of_sink(single_sink *self);
ULONG reference_sink(single_sink *self);
ULONG release_sink(single_sink *self);
