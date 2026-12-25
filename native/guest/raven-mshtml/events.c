/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: events. One goes to the handlers of the element it happens to, to those of the elements around it and to those of the
 * document: the function in an "on" property or attribute, the attached ones, the procedures VBScript names after them, and the programs that
 * listen through a connection point. */
#include "page.h"

/* ---- the event as an object ---- */

typedef struct {
	object base;
	WCHAR *type;
	happening what;
	node *source;
	BOOL stopped, prevented;
	VARIANT answer;
	int offset_x, offset_y;
	int screen_x, screen_y;
} event_object;

static event_object *of(object *self) { return (event_object *)self; }

static void destroy_event(object *self)
{
	event_object *const one = of(self);
	release_memory(one->type);
	VariantClear(&one->answer);
	if (one->source)
		object_drop(&one->source->base);
	if (one->what.from)
		object_drop(&one->what.from->base);
	if (one->what.to)
		object_drop(&one->what.to->base);
}

static HRESULT event_type(object *self, VARIANT *out) { return give_text(out, of(self)->type); }
static HRESULT event_source(object *self, VARIANT *out) { return give_node(out, of(self)->source); }
static HRESULT event_from(object *self, VARIANT *out) { return give_node(out, of(self)->what.from); }
static HRESULT event_to(object *self, VARIANT *out) { return give_node(out, of(self)->what.to); }
static HRESULT event_alt(object *self, VARIANT *out) { return give_flag(out, of(self)->what.alt); }
static HRESULT event_control(object *self, VARIANT *out) { return give_flag(out, of(self)->what.control); }
static HRESULT event_shift(object *self, VARIANT *out) { return give_flag(out, of(self)->what.shift); }
static HRESULT event_x(object *self, VARIANT *out) { return give_number(out, of(self)->what.x); }
static HRESULT event_y(object *self, VARIANT *out) { return give_number(out, of(self)->what.y); }
static HRESULT event_offset_x(object *self, VARIANT *out) { return give_number(out, of(self)->offset_x); }
static HRESULT event_offset_y(object *self, VARIANT *out) { return give_number(out, of(self)->offset_y); }
static HRESULT event_screen_x(object *self, VARIANT *out) { return give_number(out, of(self)->screen_x); }
static HRESULT event_screen_y(object *self, VARIANT *out) { return give_number(out, of(self)->screen_y); }
static HRESULT event_key(object *self, VARIANT *out) { return give_number(out, of(self)->what.key); }
static HRESULT event_button(object *self, VARIANT *out) { return give_number(out, of(self)->what.button); }
static HRESULT event_reason(object *self, VARIANT *out) { return give_number(out, 0); }
static HRESULT event_stopped(object *self, VARIANT *out) { return give_flag(out, of(self)->stopped); }
static HRESULT event_answer(object *self, VARIANT *out) { return VariantCopy(out, &of(self)->answer); }

static HRESULT put_event_key(object *self, VARIANT *value)
{
	of(self)->what.key = number_of(value, 0);
	return S_OK;
}

static HRESULT put_event_stopped(object *self, VARIANT *value)
{
	of(self)->stopped = flag_of(value);
	return S_OK;
}

static HRESULT put_event_answer(object *self, VARIANT *value)
{
	if (value->vt == VT_BOOL)
		of(self)->prevented = !value->boolVal;
	return VariantCopyInd(&of(self)->answer, value);
}

static HRESULT prevent(object *self, VARIANT *args, int count, VARIANT *out)
{
	of(self)->prevented = TRUE;
	return S_OK;
}

static HRESULT stop(object *self, VARIANT *args, int count, VARIANT *out)
{
	of(self)->stopped = TRUE;
	return S_OK;
}

static const member event_members[] = {
	{L"type", event_type},
	{L"srcElement", event_source},
	{L"target", event_source},
	{L"fromElement", event_from},
	{L"toElement", event_to},
	{L"altKey", event_alt},
	{L"ctrlKey", event_control},
	{L"shiftKey", event_shift},
	{L"x", event_x},
	{L"y", event_y},
	{L"clientX", event_x},
	{L"clientY", event_y},
	{L"offsetX", event_offset_x},
	{L"offsetY", event_offset_y},
	{L"screenX", event_screen_x},
	{L"screenY", event_screen_y},
	{L"keyCode", event_key, put_event_key},
	{L"button", event_button},
	{L"reason", event_reason},
	{L"cancelBubble", event_stopped, put_event_stopped},
	{L"returnValue", event_answer, put_event_answer},
	{L"preventDefault", .call = prevent},
	{L"stopPropagation", .call = stop},
	{0}};
static const face *const event_faces[] = {&face_IHTMLEventObj, &face_IHTMLEventObj2, NULL};
static const member *const event_tables[] = {event_members, NULL};
static class_info event_class = {event_faces, event_tables, destroy_event};

static event_object *make_event(document *page, node *source, const happening *what)
{
	event_object *const made = object_create(&event_class, sizeof *made);
	POINT place = {what->x, what->y};
	RECT box;
	if (!made)
		return NULL;
	made->what = *what;
	made->type = copy_text(what->type);
	made->what.type = made->type;
	if ((made->source = source))
		object_add(&source->base);
	if (what->from)
		object_add(&what->from->base);
	if (what->to)
		object_add(&what->to->base);
	/* Only what the pointer does has a place within the element. */
	if (source && (what->x || what->y) && element_box(source, FALSE, &box)) {
		made->offset_x = what->x + page->scroll_x - box.left;
		made->offset_y = what->y + page->scroll_y - box.top;
	}
	if (page->window)
		ClientToScreen(page->window, &place);
	made->screen_x = place.x;
	made->screen_y = place.y;
	return made;
}

HRESULT current_event(window *view, VARIANT *out) { return give_shared(out, view->event_object); }

HRESULT blank_event(window *view, VARIANT *out)
{
	const happening nothing = {L""};
	event_object *const made = make_event(view->page, NULL, &nothing);
	return made ? give_object(out, &made->base) : E_OUTOFMEMORY;
}

/* ---- handlers ---- */

static const WCHAR *plain_type(const WCHAR *name) { return StrCmpNIW(name, L"on", 2) ? name : name + 2; }

static listener *find_listener(const object *self, const WCHAR *type, IDispatch *call)
{
	listener *one;
	for (one = self->listeners; one; one = one->next)
		if (!lstrcmpiW(one->type, type) && (call ? !one->property && one->call == call : one->property))
			return one;
	return NULL;
}

static void drop_listener(object *self, listener *which)
{
	listener **at = &self->listeners;
	while (*at && *at != which)
		at = &(*at)->next;
	if (!*at)
		return;
	*at = which->next;
	release_memory(which->type);
	if (which->call)
		IDispatch_Release(which->call);
	release_memory(which);
}

static void put_listener(object *self, const WCHAR *type, IDispatch *call, BOOL property)
{
	listener *const made = allocate(sizeof *made), **at = &self->listeners;
	if (!made)
		return;
	made->type = copy_text(type);
	made->call = call;
	made->property = property;
	if (call)
		IDispatch_AddRef(call);
	while (*at)
		at = &(*at)->next;
	*at = made;
}

void add_listener(object *self, const WCHAR *type, IDispatch *call) { put_listener(self, plain_type(type), call, FALSE); }

void drop_listeners(object *self)
{
	while (self->listeners)
		drop_listener(self, self->listeners);
	while (self->sinks) {
		sink *const one = self->sinks;
		self->sinks = one->next;
		IUnknown_Release(one->call);
		release_memory(one);
	}
}

static BOOL is_node(const object *self)
{
	const member *const *table;
	for (table = self->kind->members; *table; ++table)
		if (*table == node_members)
			return TRUE;
	return FALSE;
}

static document *page_of(object *self)
{
	/* A window and a node both begin with their object and then their page. */
	return is_node(self) ? ((node *)self)->page : ((window *)self)->page;
}

static node *body_of(document *page)
{
	node *one;
	for (one = &page->base; one; one = node_after(one, &page->base))
		if (is_tag(one, L"body") || is_tag(one, L"frameset"))
			return one;
	return NULL;
}

/* The events of the window that the body's attributes handle. */
static BOOL is_window_event(const WCHAR *type)
{
	static const WCHAR *const names[] = {L"load", L"unload", L"beforeunload", L"resize", L"scroll", L"focus", L"blur", L"error", L"beforeprint", L"afterprint"};
	int index;
	for (index = 0; index < ARRAYSIZE(names); ++index)
		if (!lstrcmpiW(names[index], type))
			return TRUE;
	return FALSE;
}

/* The function that the property of an event holds: one a script put there, or what the attribute of the markup says, made a function once. */
static IDispatch *property_call(object *self, const WCHAR *type)
{
	listener *found = find_listener(self, type, NULL);
	node *owner = is_node(self) ? (node *)self : NULL;
	const WCHAR *text;
	WCHAR name[64];
	IDispatch *made;
	if (found)
		return found->call;
	if (!owner && is_window_event(type))
		owner = body_of(page_of(self));
	else if (owner && (is_tag(owner, L"body") || is_tag(owner, L"frameset")) && is_window_event(type))
		return NULL;
	if (!owner || owner->type != NODE_ELEMENT || lstrlenW(type) > 40)
		return NULL;
	wsprintfW(name, L"on%s", type);
	if (!(text = attribute_of(owner, name)))
		return NULL;
	made = compile_handler(owner->page, owner, attribute_of(owner, L"language"), text);
	put_listener(self, type, made, TRUE);
	if (made)
		IDispatch_Release(made);
	return made;
}

void forget_handler(object *self, const WCHAR *name)
{
	listener *const found = find_listener(self, plain_type(name), NULL);
	if (found)
		drop_listener(self, found);
}

HRESULT event_get(object *self, const WCHAR *name, VARIANT *out)
{
	IDispatch *const call = property_call(self, plain_type(name));
	out->vt = call ? VT_DISPATCH : VT_NULL;
	out->pdispVal = call;
	if (call)
		IDispatch_AddRef(call);
	return S_OK;
}

HRESULT event_put(object *self, const WCHAR *name, VARIANT *value)
{
	IDispatch *const call = dispatch_of(value);
	/* The body takes the handlers of the window. */
	if (is_node(self) && (is_tag((node *)self, L"body") || is_tag((node *)self, L"frameset")) && is_window_event(plain_type(name)))
		self = &page_of(self)->view->base;
	if (value->vt == VT_BSTR && is_node(self)) {
		set_attribute((node *)self, name, value->bstrVal);
		return S_OK;
	}
	forget_handler(self, name);
	/* An empty place hides what the attribute says. */
	put_listener(self, plain_type(name), call, TRUE);
	return S_OK;
}

HRESULT attach_event(object *self, VARIANT *args, int count, VARIANT *out)
{
	BSTR name;
	if (count < 2 || !dispatch_of(args + 1))
		return give_flag(out, FALSE);
	name = text_of(args);
	add_listener(self, name, dispatch_of(args + 1));
	SysFreeString(name);
	return give_flag(out, TRUE);
}

HRESULT detach_event(object *self, VARIANT *args, int count, VARIANT *out)
{
	BSTR name;
	listener *found;
	if (count < 2 || !dispatch_of(args + 1))
		return S_OK;
	name = text_of(args);
	found = find_listener(self, plain_type(name), dispatch_of(args + 1));
	if (found)
		drop_listener(self, found);
	SysFreeString(name);
	return S_OK;
}

/* ---- sending ---- */

/* FALSE of a handler keeps the usual effect from happening. */
static void take_answer(event_object *event, VARIANT *answer)
{
	if (answer->vt == VT_BOOL && !answer->boolVal)
		event->prevented = TRUE;
	else if (answer->vt == VT_BSTR) {
		VariantClear(&event->answer);
		VariantCopy(&event->answer, answer);
	}
	VariantClear(answer);
}

static void call_listeners(object *at, event_object *event, IDispatch *whose)
{
	VARIANT given, answer;
	listener *one;
	IDispatch *own, **calls;
	int count = 0, index;
	give_shared(&given, &event->base);
	VariantInit(&answer);
	if ((own = property_call(at, event->type))) {
		IDispatch_AddRef(own);
		call_function(own, object_dispatch(at), &given, 1, &answer);
		take_answer(event, &answer);
		IDispatch_Release(own);
	}
	/* The attached ones as they are now, whatever they attach or detach. */
	for (one = at->listeners; one; one = one->next)
		count += !one->property && one->call && !lstrcmpiW(one->type, event->type);
	if (count && (calls = allocate(count * sizeof *calls))) {
		index = 0;
		for (one = at->listeners; one; one = one->next)
			if (!one->property && one->call && !lstrcmpiW(one->type, event->type)) {
				calls[index++] = one->call;
				IDispatch_AddRef(one->call);
			}
		for (index = 0; index < count; ++index) {
			call_function(calls[index], whose, &given, 1, &answer);
			take_answer(event, &answer);
			IDispatch_Release(calls[index]);
		}
		release_memory(calls);
	}
	VariantClear(&given);
}

static void call_sinks(object *at, event_object *event)
{
	const event_number *number = event_numbers;
	sink *one;
	struct {
		IUnknown *call;
		BOOL takes_event;
	} calls[16];
	int count = 0, index;
	while (number->type && lstrcmpiW(number->type, event->type))
		++number;
	if (!number->type)
		return;
	for (one = at->sinks; one && count < ARRAYSIZE(calls); one = one->next)
		if (!IsEqualGUID(&one->iid, &IID_IPropertyNotifySink)) {
			calls[count].call = one->call;
			IUnknown_AddRef(one->call);
			/* The newer sets of events hand the event over. */
			calls[count++].takes_event = at->kind->events && !IsEqualGUID(&one->iid, &DIID_HTMLElementEvents) && !IsEqualGUID(&one->iid, &DIID_HTMLDocumentEvents) &&
				!IsEqualGUID(&one->iid, &DIID_HTMLWindowEvents) && !IsEqualGUID(&one->iid, &IID_IDispatch);
		}
	for (index = 0; index < count; ++index) {
		VARIANT given, answer;
		DISPPARAMS params = {&given, NULL, calls[index].takes_event, 0};
		VariantInit(&answer);
		give_shared(&given, &event->base);
		IDispatch_Invoke((IDispatch *)calls[index].call, number->id, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_METHOD, &params, &answer, NULL, NULL);
		take_answer(event, &answer);
		VariantClear(&given);
		IUnknown_Release(calls[index].call);
	}
}

static void call_procedures(object *at, event_object *event)
{
	document *const page = page_of(at);
	const WCHAR *owner = NULL;
	VARIANT answer;
	VariantInit(&answer);
	if (!page->engines)
		return;
	if (!is_node(at))
		owner = L"window";
	else if (((node *)at)->type == NODE_DOCUMENT)
		owner = L"document";
	else if (((node *)at)->type == NODE_ELEMENT && !(owner = attribute_of((node *)at, L"id")))
		owner = attribute_of((node *)at, L"name");
	if (owner && *owner && call_named(page, owner, event->type, &answer))
		take_answer(event, &answer);
}

static void send_to(object *at, event_object *event)
{
	call_listeners(at, event, object_dispatch(&page_of(at)->view->base));
	call_procedures(at, event);
	call_sinks(at, event);
}

static BOOL stays(const WCHAR *type)
{
	static const WCHAR *const names[] = {L"load", L"unload", L"beforeunload", L"focus", L"blur", L"mouseenter", L"mouseleave", L"readystatechange", L"scroll",
		L"resize", L"propertychange", L"error", L"abort", L"losecapture", L"activate", L"deactivate", L"select", L"change", L"submit", L"reset"};
	int index;
	for (index = 0; index < ARRAYSIZE(names); ++index)
		if (!lstrcmpiW(names[index], type))
			return TRUE;
	return FALSE;
}

BOOL fire(object *target, happening *what)
{
	document *const page = page_of(target);
	window *const view = page->view;
	object *const outer = view->event_object;
	object **path = NULL;
	node *const source = is_node(target) ? (node *)target : NULL, *at;
	event_object *event;
	int count = 1, index;
	BOOL goes_on;
	if (page->closing && lstrcmpW(what->type, L"unload"))
		return TRUE;
	for (at = source; at; at = at->parent)
		++count;
	if (!(event = make_event(page, source && source->type == NODE_ELEMENT ? source : NULL, what)))
		return TRUE;
	if (!(path = allocate((count + 1) * sizeof *path))) {
		object_drop(&event->base);
		return TRUE;
	}
	/* The way is as it was when the event happened, whatever its handlers move. */
	count = 0;
	path[count++] = target;
	if (source && !stays(what->type))
		for (at = source->parent; at; at = at->parent)
			path[count++] = &at->base;
	for (index = 0; index < count; ++index)
		object_add(path[index]);
	object_add(&page->base.base);
	object_add(&view->base);
	view->event_object = &event->base;
	for (index = 0; index < count && !event->stopped; ++index)
		send_to(path[index], event);
	view->event_object = outer;
	for (index = 0; index < count; ++index)
		object_drop(path[index]);
	release_memory(path);
	/* A handler may have put another key in place of the one pressed. */
	what->key = event->what.key;
	what->cancelled = event->prevented;
	goes_on = !event->prevented;
	object_drop(&event->base);
	object_drop(&view->base);
	object_drop(&page->base.base);
	return goes_on;
}

BOOL fire_simple(object *target, const WCHAR *type)
{
	happening what = {type};
	return fire(target, &what);
}

/* ---- programs that listen ---- */

typedef struct {
	IConnectionPointContainer container;
	IConnectionPoint point;
	LONG references;
	object *owner;
	IID iid;
} connection;

static DWORD next_cookie;

static HRESULT make_connection(object *owner, const IID *iid, connection **out);

static ULONG drop_connection(connection *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		object_drop(self->owner);
		release_memory(self);
	}
	return left;
}

static HRESULT WINAPI container_QueryInterface(IConnectionPointContainer *face, REFIID riid, void **out)
{
	return object_query(CONTAINING_RECORD(face, connection, container)->owner, riid, out);
}

static ULONG WINAPI container_AddRef(IConnectionPointContainer *face)
{
	return InterlockedIncrement(&CONTAINING_RECORD(face, connection, container)->references);
}

static ULONG WINAPI container_Release(IConnectionPointContainer *face) { return drop_connection(CONTAINING_RECORD(face, connection, container)); }

static HRESULT WINAPI container_EnumConnectionPoints(IConnectionPointContainer *face, IEnumConnectionPoints **out)
{
	return *out = NULL, E_NOTIMPL;
}

static HRESULT WINAPI container_FindConnectionPoint(IConnectionPointContainer *face, REFIID riid, IConnectionPoint **out)
{
	object *const owner = CONTAINING_RECORD(face, connection, container)->owner;
	const IID *const *one;
	connection *made;
	HRESULT status;
	*out = NULL;
	for (one = owner->kind->events; *one && !IsEqualGUID(*one, riid); ++one)
		;
	if (!*one && !IsEqualGUID(riid, &IID_IDispatch) && !IsEqualGUID(riid, &IID_IPropertyNotifySink))
		return CONNECT_E_NOCONNECTION;
	if (SUCCEEDED(status = make_connection(owner, riid, &made)))
		*out = &made->point;
	return status;
}

static IConnectionPointContainerVtbl container_methods = {container_QueryInterface, container_AddRef, container_Release, container_EnumConnectionPoints,
	container_FindConnectionPoint};

static HRESULT WINAPI point_QueryInterface(IConnectionPoint *face, REFIID riid, void **out)
{
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IConnectionPoint) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IConnectionPoint_AddRef(face);
	return S_OK;
}

static ULONG WINAPI point_AddRef(IConnectionPoint *face) { return InterlockedIncrement(&CONTAINING_RECORD(face, connection, point)->references); }
static ULONG WINAPI point_Release(IConnectionPoint *face) { return drop_connection(CONTAINING_RECORD(face, connection, point)); }

static HRESULT WINAPI point_GetConnectionInterface(IConnectionPoint *face, IID *out)
{
	*out = CONTAINING_RECORD(face, connection, point)->iid;
	return S_OK;
}

static HRESULT WINAPI point_GetConnectionPointContainer(IConnectionPoint *face, IConnectionPointContainer **out)
{
	return connections_query(CONTAINING_RECORD(face, connection, point)->owner, &IID_IConnectionPointContainer, (void **)out);
}

static HRESULT WINAPI point_Advise(IConnectionPoint *face, IUnknown *listening, DWORD *cookie)
{
	connection *const self = CONTAINING_RECORD(face, connection, point);
	sink *const made = allocate(sizeof *made);
	*cookie = 0;
	if (!made)
		return E_OUTOFMEMORY;
	if (FAILED(IUnknown_QueryInterface(listening, &self->iid, (void **)&made->call)) &&
		(IsEqualGUID(&self->iid, &IID_IPropertyNotifySink) || FAILED(IUnknown_QueryInterface(listening, &IID_IDispatch, (void **)&made->call)))) {
		release_memory(made);
		return CONNECT_E_CANNOTCONNECT;
	}
	made->iid = self->iid;
	made->cookie = *cookie = InterlockedIncrement((LONG *)&next_cookie);
	made->next = self->owner->sinks;
	self->owner->sinks = made;
	return S_OK;
}

static HRESULT WINAPI point_Unadvise(IConnectionPoint *face, DWORD cookie)
{
	sink **at = &CONTAINING_RECORD(face, connection, point)->owner->sinks, *found;
	while (*at && (*at)->cookie != cookie)
		at = &(*at)->next;
	if (!(found = *at))
		return CONNECT_E_NOCONNECTION;
	*at = found->next;
	IUnknown_Release(found->call);
	release_memory(found);
	return S_OK;
}

static HRESULT WINAPI point_EnumConnections(IConnectionPoint *face, IEnumConnections **out) { return *out = NULL, E_NOTIMPL; }

static IConnectionPointVtbl point_methods = {point_QueryInterface, point_AddRef, point_Release, point_GetConnectionInterface,
	point_GetConnectionPointContainer, point_Advise, point_Unadvise, point_EnumConnections};

static HRESULT make_connection(object *owner, const IID *iid, connection **out)
{
	connection *const made = allocate(sizeof *made);
	if (!(*out = made))
		return E_OUTOFMEMORY;
	made->container.lpVtbl = &container_methods;
	made->point.lpVtbl = &point_methods;
	made->references = 1;
	made->owner = owner;
	object_add(owner);
	if (iid)
		made->iid = *iid;
	return S_OK;
}

HRESULT connections_query(object *self, REFIID riid, void **out)
{
	connection *made;
	HRESULT status;
	*out = NULL;
	if (!IsEqualGUID(riid, &IID_IConnectionPointContainer))
		return E_NOINTERFACE;
	if (SUCCEEDED(status = make_connection(self, NULL, &made)))
		*out = &made->container;
	return status;
}

void notify_property(object *self, DISPID id)
{
	IUnknown *calls[16];
	sink *one;
	int count = 0, index;
	for (one = self->sinks; one && count < ARRAYSIZE(calls); one = one->next)
		if (IsEqualGUID(&one->iid, &IID_IPropertyNotifySink)) {
			calls[count++] = one->call;
			IUnknown_AddRef(one->call);
		}
	for (index = 0; index < count; ++index) {
		IPropertyNotifySink_OnChanged((IPropertyNotifySink *)calls[index], id);
		IUnknown_Release(calls[index]);
	}
}
