/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The text services of a thread: its documents, which of them has the focus, and who takes part. */
#include "manager.h"

static DWORD slot = TLS_OUT_OF_INDEXES;

void manager_start(void) { slot = TlsAlloc(); }
manager *current_manager(void) { return slot == TLS_OUT_OF_INDEXES ? NULL : TlsGetValue(slot); }
ITfThreadMgrEx *manager_interface(manager *self) { return &self->ITfThreadMgrEx_iface; }
document *manager_focus(manager *self) { return self->focus; }

static manager *self_of(ITfThreadMgrEx *iface) { return OWNER(manager, ITfThreadMgrEx_iface, iface); }

static void manager_free(manager *self)
{
	if (self->hook)
		UnhookWindowsHookEx(self->hook);
	if (self->window)
		DestroyWindow(self->window);
	if (self->focus)
		CALL(document_interface(self->focus), Release);
	self->focus = NULL;
	if (self->standing)
		CALL(document_interface(self->standing), Release);
	for (ULONG index = 0; index < self->document_count; ++index)
		document_forget_manager(self->documents[index]);
	for (ULONG index = 0; index < self->single_count; ++index)
		CALL(self->singles[index].sink, Release);
	for (ULONG index = 0; index < self->element_count; ++index)
		CALL(self->elements[index].element, Release);
	keys_free(self);
	compartments_free(&self->values);
	drop_listeners(&self->sinks);
	FREE(self->documents);
	FREE(self->places);
	FREE(self->clients);
	FREE(self->singles);
	FREE(self->elements);
	if (current_manager() == self)
		TlsSetValue(slot, NULL);
	FREE(self);
}

static HRESULT find(manager *self, const interface_place *places, UINT count, REFIID riid, void **out)
{
	return out && IsEqualIID(riid, &IID_ITfCategoryMgr) ? create_categories(NULL, riid, out) : find_interface(self, places, count, riid, out);
}

static const interface_place manager_places[] = {
	{&IID_IUnknown, offsetof(manager, ITfThreadMgrEx_iface)},
	{&IID_ITfThreadMgr, offsetof(manager, ITfThreadMgrEx_iface)},
	{&IID_ITfThreadMgrEx, offsetof(manager, ITfThreadMgrEx_iface)},
	{&IID_ITfSource, offsetof(manager, ITfSource_iface)},
	{&IID_ITfSourceSingle, offsetof(manager, ITfSourceSingle_iface)},
	{&IID_ITfKeystrokeMgr, offsetof(manager, ITfKeystrokeMgr_iface)},
	{&IID_ITfMessagePump, offsetof(manager, ITfMessagePump_iface)},
	{&IID_ITfClientId, offsetof(manager, ITfClientId_iface)},
	{&IID_ITfUIElementMgr, offsetof(manager, ITfUIElementMgr_iface)},
	{&IID_ITfCompartmentMgr, offsetof(manager, ITfCompartmentMgr_iface)},
};

HRESULT manager_find(manager *self, REFIID riid, void **out) { return find(self, manager_places, COUNT(manager_places), riid, out); }
ULONG manager_add(manager *self) { return InterlockedIncrement(&self->references); }

ULONG manager_release(manager *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		manager_free(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

MANAGER_UNKNOWN(thread, ITfThreadMgrEx_iface, ITfThreadMgrEx)
MANAGER_UNKNOWN(source, ITfSource_iface, ITfSource)
MANAGER_UNKNOWN(single, ITfSourceSingle_iface, ITfSourceSingle)
MANAGER_UNKNOWN(pump, ITfMessagePump_iface, ITfMessagePump)
MANAGER_UNKNOWN(ids, ITfClientId_iface, ITfClientId)
MANAGER_UNKNOWN(elements, ITfUIElementMgr_iface, ITfUIElementMgr)
MANAGER_UNKNOWN(values, ITfCompartmentMgr_iface, ITfCompartmentMgr)

/* ---- telling ---- */

void manager_tell_document(manager *self, document *which, BOOL begins)
{
	FOR_LISTENERS(ITfThreadMgrEventSink, sink, &self->sinks, &IID_ITfThreadMgrEventSink)
		if (begins)
			CALL(sink, OnInitDocumentMgr, document_interface(which));
		else
			CALL(sink, OnUninitDocumentMgr, document_interface(which));
}

void manager_tell_context(manager *self, context *which, BOOL pushed)
{
	FOR_LISTENERS(ITfThreadMgrEventSink, sink, &self->sinks, &IID_ITfThreadMgrEventSink)
		if (pushed)
			CALL(sink, OnPushContext, &which->ITfContext_iface);
		else
			CALL(sink, OnPopContext, &which->ITfContext_iface);
}

/* The document ends; what it was associated with is free again. */
void manager_forget(manager *self, document *which)
{
	for (ULONG index = 0; index < self->document_count; ++index)
		if (self->documents[index] == which) {
			self->documents[index] = self->documents[--self->document_count];
			break;
		}
	for (ULONG index = 0; index < self->place_count;)
		if (self->places[index].document == which)
			self->places[index] = self->places[--self->place_count];
		else
			++index;
}

/* Work that must not happen before the caller goes on comes back as a message. */
static LRESULT CALLBACK later_procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message != WM_USER)
		return DefWindowProcW(window, message, wparam, lparam);
	context *const which = (context *)lparam;
	context_later(which);
	CALL(&which->ITfContext_iface, Release);
	return 0;
}

void manager_later(manager *self, context *which)
{
	if (self && !self->window) {
		self->window = CreateWindowExW(0, L"Static", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
		if (self->window)
			SetWindowLongPtrW(self->window, GWLP_WNDPROC, (LONG_PTR)later_procedure);
	}
	CALL(&which->ITfContext_iface, AddRef);
	if (!self || !self->window || !PostMessageW(self->window, WM_USER, 0, (LPARAM)which))
		CALL(&which->ITfContext_iface, Release);
}

/* ---- the focus ---- */

static void set_focus(manager *self, document *now)
{
	document *const before = self->focus;
	if (!now && !before)
		return;
	if (now)
		CALL(document_interface(now), AddRef);
	self->focus = now;
	FOR_LISTENERS(ITfThreadMgrEventSink, sink, &self->sinks, &IID_ITfThreadMgrEventSink)
		CALL(sink, OnSetFocus, now ? document_interface(now) : NULL, before ? document_interface(before) : NULL);
	if (before)
		CALL(document_interface(before), Release);
}

static window_place *place_of(manager *self, HWND window)
{
	for (ULONG index = 0; index < self->place_count; ++index)
		if (self->places[index].window == window)
			return &self->places[index];
	return NULL;
}

/* Windows with a document of their own take the focus of the documents along with that of the keyboard. */
static LRESULT CALLBACK follow_focus(int code, WPARAM wparam, LPARAM lparam)
{
	manager *const self = current_manager();
	if (code == HCBT_SETFOCUS && self) {
		const window_place *const now = place_of(self, (HWND)wparam), *const before = place_of(self, (HWND)lparam);
		if (now)
			set_focus(self, now->document);
		else if (before && self->focus == before->document)
			set_focus(self, NULL);
	}
	return CallNextHookEx(NULL, code, wparam, lparam);
}
