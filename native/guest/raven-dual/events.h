/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dual objects: the events an object tells those who listen, as scripts and other callers by name hear them. */
#ifndef RAVEN_DUAL_EVENTS_H
#define RAVEN_DUAL_EVENTS_H

#include "dual.h"
#include <ocidl.h>

/* One event: its name, its number and how many values it brings. */
typedef struct {
	const WCHAR *name;
	DISPID id;
	int brings;
} event_name;

/* The events of a class: the interface they are of and their names. */
typedef struct {
	const IID *face;
	const event_name *names;
	int count;
} event_kind;

/* The part of an object that lets others listen. */
typedef struct {
	IConnectionPointContainer container;
	IConnectionPoint point;
	IProvideClassInfo2 class;
	thing *owner;
	const event_kind *kind;
	/* Those who listen, by the cookie each has, which is its place and one. */
	IDispatch *listeners[16];
} event_part;

void events_start(event_part *self, void *owner, const event_kind *kind);
/* What such an object answers to because of its events; for the more of its kind. */
HRESULT events_more(event_part *self, REFIID riid, void **out);
/* Tells every listener, with values in the order of the event. The values stay the caller's. */
void events_tell_all(event_part *self, DISPID id, const VARIANT *values, int count);
void events_end(event_part *self);

#endif
