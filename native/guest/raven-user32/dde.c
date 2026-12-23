/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dde_private.h"
#include "user32_private.h"

CRITICAL_SECTION dde_lock;
static struct instance *every_instance;
static DWORD last_instance = 0xdde0000;
static const WCHAR name_window[] = L"DDEMLMom", conversation_window[] = L"DDEMLConversation";
/* Tells the library's windows of a service that came or went: the first parameter is nonzero for one that came. */
static UINT service_message;

void *dde_allocate(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
void dde_free(void *memory) { HeapFree(GetProcessHeap(), 0, memory); }

struct instance *dde_instance(DWORD id)
{
	struct instance *instance;
	EnterCriticalSection(&dde_lock);
	for (instance = every_instance; instance && instance->id != id; instance = instance->next)
		;
	LeaveCriticalSection(&dde_lock);
	return instance;
}

ATOM dde_copy_atom(ATOM atom)
{
	WCHAR text[256];
	return atom >= 0xc000 && GlobalGetAtomNameW(atom, text, ARRAYSIZE(text)) ? GlobalAddAtomW(text) : atom;
}

/* ---- string handles ---- */

static void keep_string(struct instance *instance, ATOM atom)
{
	struct string_reference *known;
	EnterCriticalSection(&dde_lock);
	for (known = instance->strings; known && known->atom != atom; known = known->next)
		;
	if (!known && (known = dde_allocate(sizeof *known))) {
		known->atom = atom;
		known->next = instance->strings;
		instance->strings = known;
	}
	if (known)
		++known->count;
	LeaveCriticalSection(&dde_lock);
}

static BOOL drop_string(struct instance *instance, ATOM atom)
{
	struct string_reference **at, *known;
	EnterCriticalSection(&dde_lock);
	for (at = &instance->strings; *at && (*at)->atom != atom; at = &(*at)->next)
		;
	known = *at;
	if (known && !--known->count) {
		*at = known->next;
		dde_free(known);
	}
	LeaveCriticalSection(&dde_lock);
	if (known)
		GlobalDeleteAtom(atom);
	return known != NULL;
}

static HSZ make_string(DWORD id, const WCHAR *text)
{
	struct instance *instance = dde_instance(id);
	const int length = text ? lstrlenW(text) : 0;
	ATOM atom;
	if (!instance)
		return NULL;
	if (!length || length > 255) {
		instance->error = DMLERR_INVALIDPARAMETER;
		return NULL;
	}
	atom = GlobalAddAtomW(text);
	if (!atom) {
		instance->error = DMLERR_SYS_ERROR;
		return NULL;
	}
	keep_string(instance, atom);
	return (HSZ)(ULONG_PTR)atom;
}

static HSZ make_narrow_string(DWORD id, const char *text)
{
	WCHAR wide[258] = {0};
	if (text)
		MultiByteToWideChar(CP_ACP, 0, text, -1, wide, ARRAYSIZE(wide) - 1);
	return make_string(id, wide);
}

/* The code page names how the string is given; each form defaults to its own. */
HSZ WINAPI DdeCreateStringHandleW(DWORD id, LPCWSTR text, int page)
{
	return page == CP_WINANSI ? make_narrow_string(id, (const char *)text) : make_string(id, text);
}

HSZ WINAPI DdeCreateStringHandleA(DWORD id, LPCSTR text, int page)
{
	return page == CP_WINUNICODE ? make_string(id, (const WCHAR *)text) : make_narrow_string(id, text);
}

BOOL WINAPI DdeFreeStringHandle(DWORD id, HSZ string)
{
	struct instance *instance = dde_instance(id);
	return instance && drop_string(instance, (ATOM)(ULONG_PTR)string);
}

BOOL WINAPI DdeKeepStringHandle(DWORD id, HSZ string)
{
	struct instance *instance = dde_instance(id);
	WCHAR text[256];
	if (!instance || !string || !GlobalGetAtomNameW((ATOM)(ULONG_PTR)string, text, ARRAYSIZE(text)))
		return FALSE;
	dde_copy_atom((ATOM)(ULONG_PTR)string);
	keep_string(instance, (ATOM)(ULONG_PTR)string);
	return TRUE;
}

/* The length of the handle's string; with a buffer, as much of it as fits before a terminator, and the length copied. */
static DWORD query_string(DWORD id, HSZ string, void *buffer, DWORD room, BOOL wide)
{
	WCHAR text[256];
	char narrow[768];
	DWORD length;
	if (!dde_instance(id) || !string || !GlobalGetAtomNameW((ATOM)(ULONG_PTR)string, text, ARRAYSIZE(text)))
		return 0;
	length = wide ? (DWORD)lstrlenW(text) : (DWORD)WideCharToMultiByte(CP_ACP, 0, text, -1, narrow, sizeof narrow, NULL, NULL) - 1;
	if (!buffer)
		return length;
	if (!room)
		return 0;
	if (length > room - 1)
		length = room - 1;
	if (wide) {
		CopyMemory(buffer, text, length * sizeof *text);
		((WCHAR *)buffer)[length] = 0;
	} else {
		CopyMemory(buffer, narrow, length);
		((char *)buffer)[length] = 0;
	}
	return length;
}

DWORD WINAPI DdeQueryStringW(DWORD id, HSZ string, LPWSTR buffer, DWORD room, int page) { return query_string(id, string, buffer, room, page != CP_WINANSI); }
DWORD WINAPI DdeQueryStringA(DWORD id, HSZ string, LPSTR buffer, DWORD room, int page) { return query_string(id, string, buffer, room, page == CP_WINUNICODE); }

int WINAPI DdeCmpStringHandles(HSZ first, HSZ second) { return first < second ? -1 : first > second; }

/* ---- calls into the program ---- */

HDDEDATA dde_call(struct instance *instance, UINT type, UINT format, struct conversation *conversation, ATOM first, ATOM second, struct data *data,
	ULONG_PTR one, ULONG_PTR two)
{
	HDDEDATA answer;
	if (!instance->callback)
		return NULL;
	++instance->depth;
	if (conversation)
		++conversation->uses;
	answer = instance->callback(type, format, (HCONV)conversation, (HSZ)(ULONG_PTR)first, (HSZ)(ULONG_PTR)second, (HDDEDATA)data, one, two);
	if (conversation)
		dde_release_conversation(conversation);
	--instance->depth;
	return answer;
}

/* ---- conversations ---- */

static struct conversation *find_conversation(HCONV handle)
{
	struct conversation *found = NULL;
	EnterCriticalSection(&dde_lock);
	for (struct instance *instance = every_instance; instance && !found; instance = instance->next)
		for (found = instance->conversations; found && found != (struct conversation *)handle; found = found->next)
			;
	LeaveCriticalSection(&dde_lock);
	return found;
}

struct conversation *dde_conversation(HCONV handle)
{
	struct conversation *found = find_conversation(handle);
	return found && !found->closed ? found : NULL;
}

struct conversation *dde_ended_conversation(HCONV handle)
{
	struct conversation *found = find_conversation(handle);
	return found && found->closed ? found : NULL;
}

struct instance *dde_next_instance(const struct instance *instance)
{
	struct instance *next;
	EnterCriticalSection(&dde_lock);
	next = instance ? instance->next : every_instance;
	LeaveCriticalSection(&dde_lock);
	return next;
}

struct port *dde_port(HWND window)
{
	WCHAR name[32];
	DWORD process = 0;
	GetWindowThreadProcessId(window, &process);
	if (process != GetCurrentProcessId() || !GetClassNameW(window, name, ARRAYSIZE(name)) || lstrcmpiW(name, conversation_window))
		return NULL;
	return (struct port *)GetWindowLongPtrW(window, 0);
}

struct port *dde_open_port(struct instance *instance)
{
	struct port *port = dde_allocate(sizeof *port);
	if (!port)
		return NULL;
	port->instance = instance;
	port->window = CreateWindowExW(0, conversation_window, NULL, WS_POPUP, 0, 0, 0, 0, NULL, NULL, User32Instance, NULL);
	if (!port->window) {
		dde_free(port);
		return NULL;
	}
	SetWindowLongPtrW(port->window, 0, (LONG_PTR)port);
	return port;
}

struct conversation *dde_add_conversation(struct port *port, HWND peer, ATOM service, ATOM topic, BOOL client)
{
	struct conversation *made = dde_allocate(sizeof *made);
	if (!made)
		return NULL;
	made->instance = port->instance;
	made->port = port;
	made->peer = peer;
	made->service = dde_copy_atom(service);
	made->topic = dde_copy_atom(topic);
	made->client = client;
	made->uses = 1;
	made->status = ST_CONNECTED | (client ? ST_CLIENT : 0);
	if (GetWindowThreadProcessId(peer, NULL) == GetCurrentThreadId())
		made->status |= ST_ISLOCAL;
	made->context.cb = sizeof made->context;
	made->context.iCodePage = port->instance->wide ? CP_WINUNICODE : CP_WINANSI;
	++port->conversations;
	EnterCriticalSection(&dde_lock);
	made->next = port->instance->conversations;
	port->instance->conversations = made;
	LeaveCriticalSection(&dde_lock);
	return made;
}

static void discard_held(struct conversation *conversation)
{
	struct held_message *held;
	while ((held = conversation->held)) {
		UINT_PTR first = 0, second = 0;
		conversation->held = held->next;
		UnpackDDElParam(held->message, held->lparam, &first, &second);
		if (held->message != WM_DDE_EXECUTE) {
			GlobalDeleteAtom((ATOM)second);
			if (held->message == WM_DDE_ADVISE || held->message == WM_DDE_POKE)
				GlobalFree((HGLOBAL)first);
		}
		FreeDDElParam(held->message, held->lparam);
		dde_free(held);
	}
}

/* Drops one use of a conversation; the last one takes it away, and its window with the last conversation that goes through it. */
void dde_release_conversation(struct conversation *conversation)
{
	struct conversation **at;
	struct link *link;
	if (--conversation->uses)
		return;
	EnterCriticalSection(&dde_lock);
	for (at = &conversation->instance->conversations; *at && *at != conversation; at = &(*at)->next)
		;
	if (*at)
		*at = conversation->next;
	LeaveCriticalSection(&dde_lock);
	while ((link = conversation->links)) {
		conversation->links = link->next;
		GlobalDeleteAtom(link->item);
		dde_free(link);
	}
	discard_held(conversation);
	GlobalDeleteAtom(conversation->service);
	GlobalDeleteAtom(conversation->requested);
	GlobalDeleteAtom(conversation->topic);
	if (!--conversation->port->conversations && !conversation->port->found) {
		DestroyWindow(conversation->port->window);
		dde_free(conversation->port);
	}
	dde_free(conversation);
}

/* The partner's window stays known until it says that it ended too, so nothing it still sends is taken for another conversation's. */
void dde_end_conversation(struct conversation *conversation, BOOL tell, UINT error)
{
	if (conversation->closed)
		return;
	conversation->closed = TRUE;
	conversation->status = (conversation->status & ~ST_CONNECTED) | ST_TERMINATED;
	dde_fail_transactions(conversation, error);
	if (tell && !PostMessageW(conversation->peer, WM_DDE_TERMINATE, (WPARAM)conversation->port->window, 0))
		tell = FALSE;
	if (!tell && !conversation->ended) {
		conversation->ended = TRUE;
		dde_release_conversation(conversation);
	}
}

BOOL dde_post(struct conversation *conversation, UINT message, LPARAM lparam)
{
	return PostMessageW(conversation->peer, message, (WPARAM)conversation->port->window, lparam);
}

/* The memory of a data, poke or advise message: its flags and format, then the bytes. */
HGLOBAL dde_share(WORD flags, UINT format, const void *bytes, DWORD size)
{
	HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, 2 * sizeof(WORD) + size);
	WORD *target = memory ? GlobalLock(memory) : NULL;
	if (!target)
		return NULL;
	target[0] = flags;
	target[1] = (WORD)format;
	if (size)
		CopyMemory(target + 2, bytes, size);
	GlobalUnlock(memory);
	return memory;
}

static void partner_ended(struct conversation *conversation)
{
	if (!conversation->closed) {
		dde_post(conversation, WM_DDE_TERMINATE, 0);
		++conversation->uses;
		dde_end_conversation(conversation, FALSE, DMLERR_SERVER_DIED);
		if (!(conversation->instance->flags & CBF_SKIP_DISCONNECTS))
			dde_call(conversation->instance, XTYP_DISCONNECT, 0, conversation, 0, 0, NULL, 0, (conversation->status & ST_ISSELF) != 0);
		dde_release_conversation(conversation);
	} else if (!conversation->ended) {
		conversation->ended = TRUE;
		dde_release_conversation(conversation);
	}
}

/* A server's answer to WM_DDE_INITIATE, which it sends while the client's message is still with it. */
static void server_found(struct port *port, HWND server, ATOM service, ATOM topic)
{
	struct conversation *made = NULL;
	if (port->found && (port->all || !*port->found))
		made = dde_add_conversation(port, server, service, topic, TRUE);
	if (made) {
		made->requested = dde_copy_atom((ATOM)(ULONG_PTR)port->service);
		if (!*port->found)
			*port->found = made;
	} else {
		PostMessageW(server, WM_DDE_TERMINATE, (WPARAM)port->window, 0);
	}
	GlobalDeleteAtom(service);
	GlobalDeleteAtom(topic);
}

static LRESULT CALLBACK conversation_procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	struct port *port = (struct port *)GetWindowLongPtrW(window, 0);
	struct conversation *conversation;
	UINT_PTR first = 0, second = 0;
	if (!port || message <= WM_DDE_INITIATE || message > WM_DDE_LAST)
		return DefWindowProcW(window, message, wparam, lparam);
	for (conversation = port->instance->conversations; conversation; conversation = conversation->next)
		if (conversation->port == port && conversation->peer == (HWND)wparam && !conversation->ended)
			break;
	if (!conversation) {
		if (message == WM_DDE_ACK && port->found)
			server_found(port, (HWND)wparam, LOWORD(lparam), HIWORD(lparam));
		return 0;
	}
	++conversation->uses;
	if (message == WM_DDE_TERMINATE) {
		partner_ended(conversation);
	} else if (!conversation->client && message != WM_DDE_ACK) {
		dde_serve(conversation, message, lparam);
	} else if (message == WM_DDE_ACK || message == WM_DDE_DATA) {
		UnpackDDElParam(message, lparam, &first, &second);
		FreeDDElParam(message, lparam);
		if (message == WM_DDE_DATA)
			dde_received(conversation, (HGLOBAL)first, (ATOM)second);
		else if (conversation->client)
			dde_answered(conversation, (WORD)first, second);
		else
			dde_update_answered(conversation, (ATOM)second);
	}
	dde_release_conversation(conversation);
	return 0;
}

/* ---- instances and service names ---- */

static LRESULT CALLBACK name_procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	struct instance *instance = (struct instance *)GetWindowLongPtrW(window, 0);
	if (instance && message == WM_DDE_INITIATE) {
		dde_serve_connection(instance, (HWND)wparam, LOWORD(lparam), HIWORD(lparam));
		return 0;
	}
	if (instance && message == service_message && service_message) {
		/* The name and the one of this server alone travel with a reference each, which goes here. */
		if (!(instance->flags & (wparam ? CBF_SKIP_REGISTRATIONS : CBF_SKIP_UNREGISTRATIONS)))
			dde_call(instance, wparam ? XTYP_REGISTER : XTYP_UNREGISTER, 0, NULL, LOWORD(lparam), HIWORD(lparam), NULL, 0, 0);
		GlobalDeleteAtom(LOWORD(lparam));
		GlobalDeleteAtom(HIWORD(lparam));
		return 0;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

/* The name that reaches one server alone: the service's with the number of the server's window. */
static ATOM own_name(const struct instance *instance, ATOM service)
{
	WCHAR text[280];
	if (!GlobalGetAtomNameW(service, text, 240))
		return 0;
	wsprintfW(text + lstrlenW(text), L":(%x)", (DWORD)(ULONG_PTR)instance->window);
	return GlobalAddAtomW(text);
}

struct announcement {
	struct instance *from;
	ATOM service;
	BOOL came;
};

static BOOL CALLBACK announce_to(HWND window, LPARAM parameter)
{
	const struct announcement *what = (const struct announcement *)parameter;
	WCHAR name[32];
	ATOM service, own;
	if (window == what->from->window || !GetClassNameW(window, name, ARRAYSIZE(name)) || lstrcmpiW(name, name_window))
		return TRUE;
	service = dde_copy_atom(what->service);
	own = own_name(what->from, what->service);
	if (GetWindowThreadProcessId(window, NULL) == GetCurrentThreadId()) {
		SendMessageW(window, service_message, what->came, MAKELPARAM(service, own));
	} else if (!PostMessageW(window, service_message, what->came, MAKELPARAM(service, own))) {
		GlobalDeleteAtom(service);
		GlobalDeleteAtom(own);
	}
	return TRUE;
}

static void announce(struct instance *instance, ATOM service, BOOL came)
{
	const struct announcement what = {instance, service, came};
	EnumWindows(announce_to, (LPARAM)&what);
}

static void drop_service(struct instance *instance, struct service **at)
{
	struct service *service = *at;
	*at = service->next;
	announce(instance, service->name, FALSE);
	GlobalDeleteAtom(service->name);
	dde_free(service);
}

HDDEDATA WINAPI DdeNameService(DWORD id, HSZ name, HSZ reserved, UINT command)
{
	struct instance *instance = dde_instance(id);
	const ATOM atom = (ATOM)(ULONG_PTR)name;
	struct service **at, *made;
	if (!instance)
		return NULL;
	if (instance->flags & APPCMD_CLIENTONLY) {
		instance->error = DMLERR_DLL_USAGE;
		return NULL;
	}
	if (command & DNS_FILTERON)
		instance->filter = TRUE;
	if (command & DNS_FILTEROFF)
		instance->filter = FALSE;
	for (at = &instance->services; *at && (*at)->name != atom; at = &(*at)->next)
		;
	switch (command & (DNS_REGISTER | DNS_UNREGISTER)) {
	case 0:
		return (HDDEDATA)TRUE;
	case DNS_REGISTER:
		if (*at)
			return (HDDEDATA)TRUE;
		made = atom && dde_copy_atom(atom) ? dde_allocate(sizeof *made) : NULL;
		if (!made)
			break;
		made->name = atom;
		*at = made;
		announce(instance, atom, TRUE);
		return (HDDEDATA)TRUE;
	case DNS_UNREGISTER:
		if (!name)
			while (instance->services)
				drop_service(instance, &instance->services);
		else if (*at)
			drop_service(instance, at);
		else
			break;
		return (HDDEDATA)TRUE;
	}
	instance->error = DMLERR_INVALIDPARAMETER;
	return NULL;
}

static BOOL register_classes(void)
{
	WNDCLASSEXW class = {sizeof class};
	class.lpfnWndProc = name_procedure;
	class.cbWndExtra = sizeof(void *);
	class.hInstance = User32Instance;
	class.lpszClassName = name_window;
	if (!RegisterClassExW(&class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
		return FALSE;
	class.lpfnWndProc = conversation_procedure;
	class.lpszClassName = conversation_window;
	if (!RegisterClassExW(&class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
		return FALSE;
	service_message = RegisterWindowMessageW(L"RavenDdeService");
	return service_message != 0;
}

static UINT initialize(LPDWORD id, PFNCALLBACK callback, DWORD flags, DWORD reserved, BOOL wide)
{
	struct instance *instance;
	if (!id || reserved)
		return DMLERR_INVALIDPARAMETER;
	/* A nonzero identifier asks to initialize that instance again, with new flags. */
	if (*id) {
		instance = dde_instance(*id);
		if (!instance)
			return DMLERR_INVALIDPARAMETER;
		instance->callback = callback;
		instance->flags = flags;
		return DMLERR_NO_ERROR;
	}
	instance = register_classes() ? dde_allocate(sizeof *instance) : NULL;
	if (!instance)
		return DMLERR_SYS_ERROR;
	instance->thread = GetCurrentThreadId();
	instance->callback = callback;
	instance->flags = flags;
	instance->wide = wide;
	instance->filter = TRUE;
	instance->window = CreateWindowExW(0, name_window, NULL, WS_POPUP, 0, 0, 0, 0, NULL, NULL, User32Instance, NULL);
	if (!instance->window) {
		dde_free(instance);
		return DMLERR_SYS_ERROR;
	}
	SetWindowLongPtrW(instance->window, 0, (LONG_PTR)instance);
	EnterCriticalSection(&dde_lock);
	*id = instance->id = ++last_instance;
	instance->next = every_instance;
	every_instance = instance;
	LeaveCriticalSection(&dde_lock);
	return DMLERR_NO_ERROR;
}

UINT WINAPI DdeInitializeW(LPDWORD id, PFNCALLBACK callback, DWORD flags, DWORD reserved) { return initialize(id, callback, flags, reserved, TRUE); }
UINT WINAPI DdeInitializeA(LPDWORD id, PFNCALLBACK callback, DWORD flags, DWORD reserved) { return initialize(id, callback, flags, reserved, FALSE); }

BOOL WINAPI DdeUninitialize(DWORD id)
{
	struct instance *instance = dde_instance(id), **at;
	struct conversation *conversation, *next;
	if (!instance)
		return FALSE;
	while (instance->services)
		drop_service(instance, &instance->services);
	for (conversation = instance->conversations; conversation; conversation = next) {
		++conversation->uses;
		dde_end_conversation(conversation, TRUE, DMLERR_NO_CONV_ESTABLISHED);
		if (!conversation->ended) {
			conversation->ended = TRUE;
			dde_release_conversation(conversation);
		}
		next = conversation->next;
		dde_release_conversation(conversation);
	}
	while (instance->strings)
		drop_string(instance, instance->strings->atom);
	EnterCriticalSection(&dde_lock);
	for (at = &every_instance; *at && *at != instance; at = &(*at)->next)
		;
	if (*at)
		*at = instance->next;
	LeaveCriticalSection(&dde_lock);
	DestroyWindow(instance->window);
	dde_free(instance);
	return TRUE;
}

/* The instance's last error, which is then cleared. */
UINT WINAPI DdeGetLastError(DWORD id)
{
	struct instance *instance = dde_instance(id);
	UINT error;
	if (!instance)
		return DMLERR_INVALIDPARAMETER;
	error = instance->error;
	instance->error = DMLERR_NO_ERROR;
	return error;
}
