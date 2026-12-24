/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: samples and markers that wait until the presentation clock shows their time. */
#pragma once

#include "mf.h"

typedef struct paced paced;

typedef struct {
	/* Called for each sample at its time, one at a time and never with a lock held. */
	void (*show)(void *owner, IMFSample *sample);
	void *owner;
	/* These two may be NULL, and are called like it: after a sample has left the queue, shown or left out, and when a marker is reached. */
	void (*left)(void *owner);
	void (*reached)(void *owner);
	/* Samples are shown as they come. */
	BOOL ignores_clock;
	/* A late sample is left out when the next one is due as well. */
	BOOL skips;
} pace;

/* The stream events of the sink go to `events`, NULL for none. */
HRESULT make_paced(const pace *pace, IMFMediaEventQueue *events, paced **out);
/* Nothing is shown when it returns, nor later. */
void end_paced(paced *self);
void free_paced(paced *self);

HRESULT add_paced(paced *self, IMFSample *sample);
HRESULT mark_paced(paced *self, BOOL ends, const PROPVARIANT *context);
HRESULT flush_paced(paced *self);
HRESULT preroll_paced(paced *self);
void set_paced_clock(paced *self, IMFPresentationClock *clock);
HRESULT start_paced(paced *self, LONGLONG offset);
HRESULT stop_paced(paced *self);
HRESULT pause_paced(paced *self);
HRESULT restart_paced(paced *self);
