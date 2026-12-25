/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* A document of a thread: at most two contexts on top of each other, and an empty one that stands in while there is none. */
#include "document.h"

#define DEEPEST 2

struct document {
	ITfDocumentMgr ITfDocumentMgr_iface;
	LONG references;
	ITfSource ITfSource_iface;
	ITfCompartmentMgr ITfCompartmentMgr_iface;
	manager *own;                   /* none once the thread's manager is gone */
	context *stack[DEEPEST];
	ULONG count;
	context *empty;
	compartments values;
	listeners sinks;
};

static document *self_of(ITfDocumentMgr *iface) { return OWNER(document, ITfDocumentMgr_iface, iface); }

manager *document_manager(document *self) { return self->own; }
ITfDocumentMgr *document_interface(document *self) { return &self->ITfDocumentMgr_iface; }
context *document_top(document *self) { return self->count ? self->stack[self->count - 1] : NULL; }
void document_forget_manager(document *self) { self->own = NULL; }

/* Takes the top context away. */
static void pop(document *self)
{
	context *const top = document_top(self);
	CALL(&top->ITfContext_iface, AddRef);
	--self->count;
	if (self->own)
		manager_tell_context(self->own, top, FALSE);
	context_close(top);
	CALL(&top->ITfContext_iface, Release);
	if (!self->count && self->own)
		manager_tell_document(self->own, self, FALSE);
}

static void document_free(document *self)
{
	/* Whoever hears of the end may hold it for that long. */
	self->references = 1;
	while (self->count)
		pop(self);
	if (self->empty) {
		context_close(self->empty);
		CALL(&self->empty->ITfContext_iface, Release);
	}
	if (self->own)
		manager_forget(self->own, self);
	compartments_free(&self->values);
	drop_listeners(&self->sinks);
	FREE(self);
}

static const interface_place document_places[] = {
	{&IID_IUnknown, offsetof(document, ITfDocumentMgr_iface)},
	{&IID_ITfDocumentMgr, offsetof(document, ITfDocumentMgr_iface)},
	{&IID_ITfSource, offsetof(document, ITfSource_iface)},
	{&IID_ITfCompartmentMgr, offsetof(document, ITfCompartmentMgr_iface)},
};

UNKNOWN(document, document, ITfDocumentMgr_iface, ITfDocumentMgr)
UNKNOWN(document, document, ITfSource_iface, ITfSource)
UNKNOWN(document, document, ITfCompartmentMgr_iface, ITfCompartmentMgr)

static HRESULT WINAPI document_context(ITfDocumentMgr *iface, TfClientId client, DWORD flags, IUnknown *source, ITfContext **out, TfEditCookie *cookie)
{
	if (!out || !cookie)
		return E_INVALIDARG;
	return create_context(self_of(iface), client, source, out, cookie);
}

static HRESULT WINAPI document_push(ITfDocumentMgr *iface, ITfContext *given)
{
	document *const self = self_of(iface);
	context *const added = context_of(given);
	if (!added || added->document)
		return E_INVALIDARG;
	if (self->count == DEEPEST)
		return TF_E_STACKFULL;
	const HRESULT result = context_open(added, self);
	if (FAILED(result))
		return result;
	self->stack[self->count++] = added;
	if (self->own) {
		if (self->count == 1)
			manager_tell_document(self->own, self, TRUE);
		manager_tell_context(self->own, added, TRUE);
	}
	return S_OK;
}
