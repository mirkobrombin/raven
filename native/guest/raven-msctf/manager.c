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

static HRESULT WINAPI thread_associate(ITfThreadMgrEx *iface, HWND window, ITfDocumentMgr *given, ITfDocumentMgr **out)
{
	manager *const self = self_of(iface);
	document *const now = document_of(given);
	if (out)
		*out = NULL;
	if (!IsWindow(window) || !out || (given && !now))
		return E_INVALIDARG;
	window_place *place = place_of(self, window);
	document *const before = place ? place->document : self->standing;
	if (before) {
		*out = document_interface(before);
		CALL(*out, AddRef);
	}
	if (now && !place)
		place = grow((void **)&self->places, &self->place_count, &self->place_room, sizeof *place);
	if (now && !place)
		return E_OUTOFMEMORY;
	if (now)
		*place = (window_place){window, now};
	else if (place)
		*place = self->places[--self->place_count];
	if (now && !self->hook)
		self->hook = SetWindowsHookExW(WH_CBT, follow_focus, NULL, GetCurrentThreadId());
	if (GetFocus() == window)
		set_focus(self, now);
	return S_OK;
}

static HRESULT WINAPI thread_get_focus(ITfThreadMgrEx *iface, ITfDocumentMgr **out)
{
	const manager *const self = self_of(iface);
	if (!out)
		return E_INVALIDARG;
	*out = self->focus ? document_interface(self->focus) : NULL;
	if (!*out)
		return S_FALSE;
	CALL(*out, AddRef);
	return S_OK;
}

static HRESULT WINAPI thread_set_focus(ITfThreadMgrEx *iface, ITfDocumentMgr *given)
{
	document *const now = document_of(given);
	if (given && !now)
		return E_INVALIDARG;
	set_focus(self_of(iface), now);
	return S_OK;
}

static HRESULT WINAPI thread_has_focus(ITfThreadMgrEx *iface, BOOL *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = GetWindowThreadProcessId(GetForegroundWindow(), NULL) == GetCurrentThreadId();
	return S_OK;
}

/* ---- who takes part ---- */

HRESULT manager_client(manager *self, REFCLSID class, TfClientId *out)
{
	for (ULONG index = 0; index < self->client_count; ++index)
		if (IsEqualCLSID(&self->clients[index].class, class)) {
			*out = self->clients[index].id;
			return S_OK;
		}
	client *const place = grow((void **)&self->clients, &self->client_count, &self->client_room, sizeof *place);
	if (!place)
		return E_OUTOFMEMORY;
	*place = (client){*class, next_cookie()};
	*out = place->id;
	return S_OK;
}

const client *manager_known(const manager *self, TfClientId id)
{
	for (ULONG index = 0; index < self->client_count; ++index)
		if (self->clients[index].id == id)
			return &self->clients[index];
	return NULL;
}

static HRESULT WINAPI ids_get(ITfClientId *iface, REFCLSID class, TfClientId *out)
{
	return class && out ? manager_client(OWNER(manager, ITfClientId_iface, iface), class, out) : E_INVALIDARG;
}

static HRESULT new_document(manager *self, ITfDocumentMgr **out)
{
	document **const place = grow((void **)&self->documents, &self->document_count, &self->document_room, sizeof *place);
	if (!place)
		return E_OUTOFMEMORY;
	const HRESULT result = create_document(self, out);
	if (SUCCEEDED(result))
		*place = document_of(*out);
	else
		--self->document_count;
	return result;
}

static HRESULT WINAPI thread_activate(ITfThreadMgrEx *iface, TfClientId *out, DWORD flags)
{
	manager *const self = self_of(iface);
	if (!out)
		return E_INVALIDARG;
	if (!self->activations++) {
		self->flags = flags;
		self->client = next_cookie();
		bridge_start();
		if (!(flags & TF_TMAE_NOACTIVATETIP))
			start_default_service();
	}
	*out = self->client;
	return S_OK;
}

static HRESULT WINAPI thread_activate_plain(ITfThreadMgrEx *iface, TfClientId *out) { return thread_activate(iface, out, 0); }

static HRESULT WINAPI thread_deactivate(ITfThreadMgrEx *iface)
{
	manager *const self = self_of(iface);
	if (!self->activations || --self->activations)
		return S_OK;
	set_focus(self, NULL);
	stop_active_service();
	return S_OK;
}

static HRESULT WINAPI thread_flags(ITfThreadMgrEx *iface, DWORD *out)
{
	const manager *const self = self_of(iface);
	if (!out)
		return E_INVALIDARG;
	*out = self->activations ? self->flags | TF_TMF_ACTIVATED : 0;
	return S_OK;
}

static HRESULT WINAPI thread_document(ITfThreadMgrEx *iface, ITfDocumentMgr **out) { return out ? new_document(self_of(iface), out) : E_INVALIDARG; }

static HRESULT WINAPI thread_documents(ITfThreadMgrEx *iface, IEnumTfDocumentMgrs **out)
{
	const manager *const self = self_of(iface);
	ITfDocumentMgr **const all = ALLOC((self->document_count + 1) * sizeof *all);
	if (!all)
		return E_OUTOFMEMORY;
	for (ULONG index = 0; index < self->document_count; ++index)
		all[index] = document_interface(self->documents[index]);
	const HRESULT result = create_list(LIST_DOCUMENTS, all, self->document_count, (void **)out);
	FREE(all);
	return result;
}

static HRESULT WINAPI thread_provider(ITfThreadMgrEx *iface, REFCLSID class, ITfFunctionProvider **out)
{
	const manager *const self = self_of(iface);
	if (!class || !out)
		return E_INVALIDARG;
	*out = NULL;
	for (ULONG index = 0; index < self->single_count; ++index) {
		const client *const from = manager_known(self, self->singles[index].client);
		if (from && IsEqualCLSID(&from->class, class) && IsEqualIID(&self->singles[index].iid, &IID_ITfFunctionProvider)) {
			*out = (ITfFunctionProvider *)self->singles[index].sink;
			CALL(*out, AddRef);
			return S_OK;
		}
	}
	return TF_E_NOPROVIDER;
}

static HRESULT WINAPI thread_providers(ITfThreadMgrEx *iface, IEnumTfFunctionProviders **out)
{
	const manager *const self = self_of(iface);
	IUnknown **const all = ALLOC((self->single_count + 1) * sizeof *all);
	ULONG count = 0;
	if (!all)
		return E_OUTOFMEMORY;
	for (ULONG index = 0; index < self->single_count; ++index)
		if (IsEqualIID(&self->singles[index].iid, &IID_ITfFunctionProvider))
			all[count++] = self->singles[index].sink;
	const HRESULT result = create_list(LIST_PROVIDERS, all, count, (void **)out);
	FREE(all);
	return result;
}

static HRESULT WINAPI thread_global(ITfThreadMgrEx *iface, ITfCompartmentMgr **out) { return global_compartments(out); }

static ITfThreadMgrExVtbl thread_methods = {thread_query, thread_add, thread_release, thread_activate_plain, thread_deactivate, thread_document,
	thread_documents, thread_get_focus, thread_set_focus, thread_associate, thread_has_focus, thread_provider, thread_providers, thread_global,
	thread_activate, thread_flags};

/* ---- who listens ---- */

static HRESULT WINAPI source_listen(ITfSource *iface, REFIID iid, IUnknown *sink, DWORD *cookie)
{
	static const IID *const known[] = {&IID_ITfThreadMgrEventSink, &IID_ITfThreadFocusSink, &IID_ITfKeyTraceEventSink, &IID_ITfUIElementSink,
		&IID_ITfActiveLanguageProfileNotifySink, &IID_ITfInputProcessorProfileActivationSink};
	return add_listener(&OWNER(manager, ITfSource_iface, iface)->sinks, known, COUNT(known), iid, sink, cookie);
}

static HRESULT WINAPI source_deafen(ITfSource *iface, DWORD cookie) { return drop_listener(&OWNER(manager, ITfSource_iface, iface)->sinks, cookie); }

const listeners *manager_sinks(const manager *self) { return &self->sinks; }

static ITfSourceVtbl source_methods = {source_query, source_add, source_release, source_listen, source_deafen};

static HRESULT WINAPI single_listen(ITfSourceSingle *iface, TfClientId from, REFIID iid, IUnknown *sink)
{
	manager *const self = OWNER(manager, ITfSourceSingle_iface, iface);
	IUnknown *found;
	if (!iid || !sink)
		return E_INVALIDARG;
	if (!IsEqualIID(iid, &IID_ITfFunctionProvider) || !manager_known(self, from) || FAILED(CALL(sink, QueryInterface, iid, (void **)&found)))
		return CONNECT_E_CANNOTCONNECT;
	for (ULONG index = 0; index < self->single_count; ++index)
		if (self->singles[index].client == from && IsEqualIID(&self->singles[index].iid, iid)) {
			CALL(found, Release);
			return CONNECT_E_ADVISELIMIT;
		}
	single_sink *const place = grow((void **)&self->singles, &self->single_count, &self->single_room, sizeof *place);
	if (!place) {
		CALL(found, Release);
		return E_OUTOFMEMORY;
	}
	*place = (single_sink){from, *iid, found};
	return S_OK;
}

static HRESULT WINAPI single_deafen(ITfSourceSingle *iface, TfClientId from, REFIID iid)
{
	manager *const self = OWNER(manager, ITfSourceSingle_iface, iface);
	if (!iid)
		return E_INVALIDARG;
	for (ULONG index = 0; index < self->single_count; ++index)
		if (self->singles[index].client == from && IsEqualIID(&self->singles[index].iid, iid)) {
			IUnknown *const sink = self->singles[index].sink;
			self->singles[index] = self->singles[--self->single_count];
			CALL(sink, Release);
			return S_OK;
		}
	return CONNECT_E_NOCONNECTION;
}

static ITfSourceSingleVtbl single_methods = {single_query, single_add, single_release, single_listen, single_deafen};

/* ---- messages ---- */

static HRESULT WINAPI pump_peek_a(ITfMessagePump *iface, MSG *message, HWND window, UINT from, UINT to, UINT remove, BOOL *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = PeekMessageA(message, window, from, to, remove);
	return S_OK;
}

static HRESULT WINAPI pump_get_a(ITfMessagePump *iface, MSG *message, HWND window, UINT from, UINT to, BOOL *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = GetMessageA(message, window, from, to);
	return S_OK;
}

static HRESULT WINAPI pump_peek_w(ITfMessagePump *iface, MSG *message, HWND window, UINT from, UINT to, UINT remove, BOOL *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = PeekMessageW(message, window, from, to, remove);
	return S_OK;
}

static HRESULT WINAPI pump_get_w(ITfMessagePump *iface, MSG *message, HWND window, UINT from, UINT to, BOOL *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = GetMessageW(message, window, from, to);
	return S_OK;
}

static ITfMessagePumpVtbl pump_methods = {pump_query, pump_add, pump_release, pump_peek_a, pump_get_a, pump_peek_w, pump_get_w};

/* ---- what input methods show ---- */

static manager *of_elements(ITfUIElementMgr *iface) { return OWNER(manager, ITfUIElementMgr_iface, iface); }

static shown_element *element_of(manager *self, DWORD id)
{
	for (ULONG index = 0; index < self->element_count; ++index)
		if (self->elements[index].id == id)
			return &self->elements[index];
	return NULL;
}

/* The program may say that it shows the element itself. */
static HRESULT WINAPI elements_begin(ITfUIElementMgr *iface, ITfUIElement *element, BOOL *show, DWORD *id)
{
	manager *const self = of_elements(iface);
	if (!element || !show || !id)
		return E_INVALIDARG;
	shown_element *const place = grow((void **)&self->elements, &self->element_count, &self->element_room, sizeof *place);
	if (!place)
		return E_OUTOFMEMORY;
	*place = (shown_element){*id = next_cookie(), element};
	CALL(element, AddRef);
	*show = TRUE;
	FOR_LISTENERS(ITfUIElementSink, sink, &self->sinks, &IID_ITfUIElementSink) {
		BOOL one = TRUE;
		if (SUCCEEDED(CALL(sink, BeginUIElement, *id, &one)) && !one)
			*show = FALSE;
	}
	return S_OK;
}

static HRESULT WINAPI elements_update(ITfUIElementMgr *iface, DWORD id)
{
	manager *const self = of_elements(iface);
	if (!element_of(self, id))
		return E_INVALIDARG;
	FOR_LISTENERS(ITfUIElementSink, sink, &self->sinks, &IID_ITfUIElementSink)
		CALL(sink, UpdateUIElement, id);
	return S_OK;
}

static HRESULT WINAPI elements_end(ITfUIElementMgr *iface, DWORD id)
{
	manager *const self = of_elements(iface);
	if (!element_of(self, id))
		return E_INVALIDARG;
	FOR_LISTENERS(ITfUIElementSink, sink, &self->sinks, &IID_ITfUIElementSink)
		CALL(sink, EndUIElement, id);
	shown_element *const place = element_of(self, id);
	if (place) {
		ITfUIElement *const element = place->element;
		*place = self->elements[--self->element_count];
		CALL(element, Release);
	}
	return S_OK;
}

static HRESULT WINAPI elements_get(ITfUIElementMgr *iface, DWORD id, ITfUIElement **out)
{
	const shown_element *const place = element_of(of_elements(iface), id);
	if (!out)
		return E_INVALIDARG;
	*out = place ? place->element : NULL;
	if (!place)
		return E_INVALIDARG;
	CALL(*out, AddRef);
	return S_OK;
}

static HRESULT WINAPI elements_list(ITfUIElementMgr *iface, IEnumTfUIElements **out)
{
	const manager *const self = of_elements(iface);
	ITfUIElement **const all = ALLOC((self->element_count + 1) * sizeof *all);
	if (!all)
		return E_OUTOFMEMORY;
	for (ULONG index = 0; index < self->element_count; ++index)
		all[index] = self->elements[index].element;
	const HRESULT result = create_list(LIST_ELEMENTS, all, self->element_count, (void **)out);
	FREE(all);
	return result;
}

static ITfUIElementMgrVtbl elements_methods = {elements_query, elements_add, elements_release, elements_begin, elements_update, elements_end, elements_get,
	elements_list};

/* ---- its values ---- */

static HRESULT WINAPI values_get(ITfCompartmentMgr *iface, REFGUID name, ITfCompartment **out)
{
	return compartments_get(&OWNER(manager, ITfCompartmentMgr_iface, iface)->values, (IUnknown *)iface, name, out);
}

static HRESULT WINAPI values_clear(ITfCompartmentMgr *iface, TfClientId from, REFGUID name)
{
	return compartments_clear(&OWNER(manager, ITfCompartmentMgr_iface, iface)->values, from, name);
}

static HRESULT WINAPI values_list(ITfCompartmentMgr *iface, IEnumGUID **out)
{
	return compartments_list(&OWNER(manager, ITfCompartmentMgr_iface, iface)->values, out);
}

static ITfCompartmentMgrVtbl values_methods = {values_query, values_add, values_release, values_get, values_clear, values_list};

/* A thread has one manager for as long as someone holds it. */
HRESULT create_manager(IUnknown *outer, REFIID riid, void **out)
{
	static ITfClientIdVtbl ids_methods = {ids_query, ids_add, ids_release, ids_get};
	manager *self = current_manager();
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	if (self)
		return manager_find(self, riid, out);
	self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	*self = (manager){{&thread_methods}, 1, {&source_methods}, {&single_methods}, {&keys_methods}, {&pump_methods}, {&ids_methods}, {&elements_methods},
		{&values_methods}};
	InterlockedIncrement(&objects);
	TlsSetValue(slot, self);
	/* Windows gives every thread a document of its own, which has the focus until the program sets another one. */
	ITfDocumentMgr *standing;
	if (SUCCEEDED(new_document(self, &standing))) {
		self->standing = document_of(standing);
		set_focus(self, self->standing);
	}
	const HRESULT result = manager_find(self, riid, out);
	manager_release(self);
	return result;
}
