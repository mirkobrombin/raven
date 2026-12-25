/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The parts of a document, whose text lies in the program: contexts, places in the text, values along it and compositions. */
#pragma once

#include "msctf.h"

typedef struct range range;
typedef struct property property;
typedef struct composition composition;
typedef struct session session;

/* A part of the text that moves along with it. */
struct range {
	ITfRangeACP ITfRangeACP_iface;
	LONG references;
	context *owner;
	LONG from, to;
	TfGravity start, end;
	range *next, **place;
};

typedef struct {
	LONG from, to;
	VARIANT value;
} run;

/* Values along the text, which live as long as the context. */
struct property {
	ITfProperty ITfProperty_iface;
	context *owner;
	GUID name;
	run *runs;
	ULONG count, room;
	property *next;
};

struct composition {
	ITfComposition ITfComposition_iface;
	LONG references;
	ITfCompositionView ITfCompositionView_iface;
	context *owner;                 /* none once it ended */
	range *extent;
	ITfCompositionSink *sink;
	composition *next;
};

/* What changed since the last time it was told: text for an identifier of zeros. */
typedef struct {
	GUID name;
	LONG from, to;
} changed_part;

struct context {
	ITfContext ITfContext_iface;
	LONG references;
	ITfSource ITfSource_iface;
	ITfSourceSingle ITfSourceSingle_iface;
	ITfCompartmentMgr ITfCompartmentMgr_iface;
	ITfInsertAtSelection ITfInsertAtSelection_iface;
	ITfContextOwnerCompositionServices ITfContextOwnerCompositionServices_iface;
	ITfContextOwnerServices ITfContextOwnerServices_iface;
	ITfMouseTracker ITfMouseTracker_iface;
	ITextStoreACPSink ITextStoreACPSink_iface;
	ITextStoreACPServices ITextStoreACPServices_iface;
	document *document;             /* while it is on the document's stack */
	ITextStoreACP *store;
	ITfContextOwnerCompositionSink *composer;
	BOOL own_store, second_store;   /* the text is kept here; the program's text has no window of its own */
	TfClientId client, writer;
	TfEditCookie cookie, store_cookie;
	DWORD lock;
	compartments values;
	listeners sinks;
	range *ranges;
	property *properties;
	composition *compositions;
	session *sessions;
	changed_part *changed;
	ULONG changed_count, changed_room;
	BOOL selection_changed;
};

manager *document_manager(document *self);
ITfDocumentMgr *document_interface(document *self);
/* The context on top, without a reference; none for a document without one. */
context *document_top(document *self);
void document_forget_manager(document *self);
document *document_of(ITfDocumentMgr *iface);
