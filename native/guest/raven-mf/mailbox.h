/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: the events of sources and sinks, brought in order to the one thread that handles them. */
#pragma once

#include "mf.h"

typedef struct mailbox mailbox;
typedef struct listener listener;

/* An event, and who sent it. The one who takes it releases the event and the listener. */
typedef struct {
	listener *from;
	IMFMediaEvent *event;
} letter;

HRESULT make_mailbox(mailbox **out);
/* Drops what is in it and takes nothing more; listeners that are still called keep it until then. */
void close_mailbox(mailbox *box);
/* Wakes whoever waits. */
void ring_mailbox(mailbox *box);
void wait_mailbox(mailbox *box);
/* FALSE when it is empty. */
BOOL take_letter(mailbox *box, letter *out);

/* Listens to a generator until told to stop; `subject` is what its events are about. */
HRESULT listen_to(mailbox *box, IUnknown *generator, void *subject, listener **out);
/* NULL once nobody listens any more. */
void *subject_of(listener *self);
void stop_listening(listener *self);
void release_listener(listener *self);
