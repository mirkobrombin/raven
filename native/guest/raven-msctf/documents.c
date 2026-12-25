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

static HRESULT WINAPI document_pop(ITfDocumentMgr *iface, DWORD flags)
{
	document *const self = self_of(iface);
	if (flags & ~TF_POPF_ALL)
		return E_INVALIDARG;
	/* The first context leaves only with all of them. */
	if (self->count < (flags & TF_POPF_ALL ? 1u : 2u))
		return E_FAIL;
	do
		pop(self);
	while ((flags & TF_POPF_ALL) && self->count);
	return S_OK;
}

static HRESULT give(document *self, ULONG index, ITfContext **out)
{
	TfEditCookie cookie;
	ITfContext *made;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!self->count && !self->empty && SUCCEEDED(create_context(self, 0, NULL, &made, &cookie))) {
		if (SUCCEEDED(context_open(context_of(made), self)))
			self->empty = context_of(made);
		else
			CALL(made, Release);
	}
	context *const found = self->count ? self->stack[index] : self->empty;
	if (!found)
		return E_OUTOFMEMORY;
	*out = &found->ITfContext_iface;
	CALL(*out, AddRef);
	return S_OK;
}

static HRESULT WINAPI document_get_top(ITfDocumentMgr *iface, ITfContext **out)
{
	document *const self = self_of(iface);
	return give(self, self->count ? self->count - 1 : 0, out);
}

static HRESULT WINAPI document_get_base(ITfDocumentMgr *iface, ITfContext **out) { return give(self_of(iface), 0, out); }

static HRESULT WINAPI document_contexts(ITfDocumentMgr *iface, IEnumTfContexts **out)
{
	const document *const self = self_of(iface);
	ITfContext *all[DEEPEST];
	for (ULONG index = 0; index < self->count; ++index)
		all[index] = &self->stack[index]->ITfContext_iface;
	return create_list(LIST_CONTEXTS, all, self->count, (void **)out);
}

static ITfDocumentMgrVtbl document_methods = {document_ITfDocumentMgr_iface_query, document_ITfDocumentMgr_iface_add,
	document_ITfDocumentMgr_iface_release, document_context, document_push, document_pop, document_get_top, document_get_base, document_contexts};

document *document_of(ITfDocumentMgr *iface) { return iface && iface->lpVtbl == &document_methods ? self_of(iface) : NULL; }

static HRESULT WINAPI source_listen(ITfSource *iface, REFIID iid, IUnknown *sink, DWORD *cookie)
{
	static const IID *const known[] = {&IID_ITfTransitoryExtensionSink};
	return add_listener(&OWNER(document, ITfSource_iface, iface)->sinks, known, COUNT(known), iid, sink, cookie);
}

static HRESULT WINAPI source_deafen(ITfSource *iface, DWORD cookie) { return drop_listener(&OWNER(document, ITfSource_iface, iface)->sinks, cookie); }

static HRESULT WINAPI values_get(ITfCompartmentMgr *iface, REFGUID name, ITfCompartment **out)
{
	return compartments_get(&OWNER(document, ITfCompartmentMgr_iface, iface)->values, (IUnknown *)iface, name, out);
}

static HRESULT WINAPI values_clear(ITfCompartmentMgr *iface, TfClientId client, REFGUID name)
{
	return compartments_clear(&OWNER(document, ITfCompartmentMgr_iface, iface)->values, client, name);
}

static HRESULT WINAPI values_list(ITfCompartmentMgr *iface, IEnumGUID **out)
{
	return compartments_list(&OWNER(document, ITfCompartmentMgr_iface, iface)->values, out);
}

HRESULT create_document(manager *own, ITfDocumentMgr **out)
{
	static ITfSourceVtbl source_methods = {document_ITfSource_iface_query, document_ITfSource_iface_add, document_ITfSource_iface_release, source_listen,
		source_deafen};
	static ITfCompartmentMgrVtbl values_methods = {document_ITfCompartmentMgr_iface_query, document_ITfCompartmentMgr_iface_add,
		document_ITfCompartmentMgr_iface_release, values_get, values_clear, values_list};
	document *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	*self = (document){{&document_methods}, 1, {&source_methods}, {&values_methods}, own};
	InterlockedIncrement(&objects);
	*out = &self->ITfDocumentMgr_iface;
	return S_OK;
}
