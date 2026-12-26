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

HRESULT context_open(context *self, document *owner);
void context_close(context *self);
context *context_of(ITfContext *iface);
BOOL may_read(const context *self, TfEditCookie cookie);
BOOL may_write(const context *self, TfEditCookie cookie);
/* The text changed: everything that has a place in it moves. */
void context_moved(context *self, const TS_TEXTCHANGE *change);
void context_changed(context *self, REFGUID name, LONG from, LONG to);
/* A lock came free for work that waited for a later moment. */
void context_later(context *self);
HRESULT context_end(context *self, LONG *out);

HRESULT create_range(context *owner, LONG from, LONG to, range **out);
/* The range behind an interface, when it is one of this context. */
range *range_of(const context *owner, ITfRange *iface);
void ranges_moved(context *self, const TS_TEXTCHANGE *change);

HRESULT get_property(context *owner, REFGUID name, ITfProperty **out);
HRESULT get_app_property(context *owner, REFGUID name, ITfReadOnlyProperty **out);
HRESULT track_properties(context *owner, const GUID **names, ULONG count, const GUID **app_names, ULONG app_count, ITfReadOnlyProperty **out);
HRESULT list_properties(context *owner, IEnumTfProperties **out);
void properties_moved(context *self, const TS_TEXTCHANGE *change);
void properties_free(context *self);
extern const GUID composing_property;

HRESULT start_composition(context *owner, range *extent, ITfCompositionSink *sink, composition **out);
void end_composition(composition *self);
/* Ends it for someone else, who is told. */
void terminate_composition(composition *self, TfEditCookie cookie);
void tell_composer(composition *self, range *moved);
composition *composition_around(const context *owner, LONG from, LONG to);
composition *composition_of(const context *owner, ITfCompositionView *iface);
HRESULT list_compositions(context *owner, const range *within, IEnumITfCompositionView **out);

HRESULT create_store(ITextStoreACP **out);

/* What stands between the program and the input method of the desktop, bridge.c. */
void bridge_start(void);
void bridge_forget(const context *self);
HRESULT bridge_attribute(REFGUID name, ITfDisplayAttributeInfo **out);
HRESULT bridge_attributes(ITfDisplayAttributeInfo *out[3]);

document *manager_focus(manager *self);
void manager_later(manager *self, context *which);
void manager_tell_document(manager *self, document *which, BOOL begins);
void manager_tell_context(manager *self, context *which, BOOL pushed);
void manager_forget(manager *self, document *which);
