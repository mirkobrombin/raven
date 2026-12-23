/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dde_private.h"

static BOOL registered(const struct instance *instance, ATOM service)
{
	WCHAR asked[256], own[280];
	const struct service *known;
	for (known = instance->services; known; known = known->next) {
		if (known->name == service)
			return TRUE;
		if (GlobalGetAtomNameW(service, asked, ARRAYSIZE(asked)) && GlobalGetAtomNameW(known->name, own, 240)) {
			wsprintfW(own + lstrlenW(own), L":(%x)", (DWORD)(ULONG_PTR)instance->window);
			if (!lstrcmpiW(asked, own))
				return TRUE;
		}
	}
	return FALSE;
}

static void accept_connection(struct instance *instance, HWND client, ATOM service, ATOM topic, BOOL self)
{
	struct port *port = dde_open_port(instance);
	struct conversation *conversation = port ? dde_add_conversation(port, client, service, topic, FALSE) : NULL;
	if (!conversation) {
		instance->error = DMLERR_MEMORY_ERROR;
		return;
	}
	if (self)
		conversation->status |= ST_ISSELF;
	conversation->requested = dde_copy_atom(service);
	++conversation->uses;
	/* The client takes the two names over. */
	SendMessageW(client, WM_DDE_ACK, (WPARAM)port->window, MAKELPARAM(dde_copy_atom(service), dde_copy_atom(topic)));
	if (!(instance->flags & CBF_SKIP_CONNECT_CONFIRMS))
		dde_call(instance, XTYP_CONNECT_CONFIRM, 0, conversation, topic, service, NULL, 0, self);
	dde_release_conversation(conversation);
}

/* A client asks every window for a conversation; either name may be left open, and the program then lists what it has. */
void dde_serve_connection(struct instance *instance, HWND client, ATOM service, ATOM topic)
{
	const HSZPAIR *pairs;
	struct data *list;
	HDDEDATA answer;
	const struct port *port = dde_port(client);
	const BOOL self = port && port->instance == instance;
	if (instance->flags & (APPCMD_CLIENTONLY | CBF_FAIL_CONNECTIONS))
		return;
	if (self && (instance->flags & CBF_FAIL_SELFCONNECTIONS))
		return;
	if (instance->filter && (service ? !registered(instance, service) : !instance->services))
		return;
	if (service && topic) {
		if (dde_call(instance, XTYP_CONNECT, 0, NULL, topic, service, NULL, 0, self))
			accept_connection(instance, client, service, topic, self);
		return;
	}
	answer = dde_call(instance, XTYP_WILDCONNECT, 0, NULL, topic, service, NULL, 0, self);
	list = dde_find_data(answer);
	if (!list)
		return;
	pairs = (const HSZPAIR *)list->bytes;
	for (DWORD index = 0; index < list->size / sizeof *pairs && pairs[index].hszSvc && pairs[index].hszTopic; ++index)
		accept_connection(instance, client, (ATOM)(ULONG_PTR)pairs[index].hszSvc, (ATOM)(ULONG_PTR)pairs[index].hszTopic, self);
	dde_took_data(answer);
}

/* Sends the data of an item: what the client asked for, or an update of a link. */
static BOOL send_data(struct conversation *conversation, ATOM item, UINT format, WORD flags, const struct data *data)
{
	HGLOBAL memory = data ? dde_share(flags, format, data->bytes, data->size) : NULL;
	LPARAM lparam;
	if (data && !memory)
		return FALSE;
	lparam = PackDDElParam(WM_DDE_DATA, (UINT_PTR)memory, dde_copy_atom(item));
	if (lparam && dde_post(conversation, WM_DDE_DATA, lparam))
		return TRUE;
	GlobalDeleteAtom(item);
	GlobalFree(memory);
	if (lparam)
		FreeDDElParam(WM_DDE_DATA, lparam);
	return FALSE;
}

static void answer(struct conversation *conversation, WORD status, UINT_PTR second)
{
	const LPARAM lparam = PackDDElParam(WM_DDE_ACK, status, second);
	if (!dde_post(conversation, WM_DDE_ACK, lparam))
		FreeDDElParam(WM_DDE_ACK, lparam);
}

static struct link **find_link(struct conversation *conversation, ATOM item, WORD format)
{
	struct link **at;
	for (at = &conversation->links; *at && ((*at)->item != item || (*at)->format != format); at = &(*at)->next)
		;
	return at;
}

/* A program of ANSI strings may be sent a command in Unicode and the other way round; a command starts with a bracket, so its second
 * byte tells which it is. */
static struct data *command_data(struct instance *instance, const BYTE *bytes, DWORD size)
{
	const BOOL wide = size >= 2 && bytes[0] && !bytes[1];
	struct data *data = NULL;
	void *text;
	int length;
	if (wide == instance->wide || size < 2)
		return dde_make_data(instance->id, bytes, size, 0, NULL, 0, 0);
	length = wide ? WideCharToMultiByte(CP_ACP, 0, (const WCHAR *)bytes, size / 2, NULL, 0, NULL, NULL) :
		MultiByteToWideChar(CP_ACP, 0, (const char *)bytes, size, NULL, 0) * 2;
	text = dde_allocate(length + 2);
	if (!text)
		return NULL;
	if (wide)
		WideCharToMultiByte(CP_ACP, 0, (const WCHAR *)bytes, size / 2, text, length, NULL, NULL);
	else
		MultiByteToWideChar(CP_ACP, 0, (const char *)bytes, size, text, length / 2);
	data = dde_make_data(instance->id, text, length, 0, NULL, 0, 0);
	dde_free(text);
	return data;
}

/* Asks the program about a transaction and answers the client; FALSE when the program blocked it, so it has to come again. */
static BOOL serve_now(struct conversation *conversation, UINT message, LPARAM lparam)
{
	struct instance *instance = conversation->instance;
	UINT_PTR first = 0, second = 0;
	const WORD *options;
	struct data *data = NULL;
	struct link **at, *link;
	HDDEDATA reply = NULL;
	WORD status = 0, format, flags = 0;
	ATOM item;
	if (!UnpackDDElParam(message, lparam, &first, &second))
		return TRUE;
	item = (ATOM)second;
	format = (WORD)first;
	switch (message) {
	case WM_DDE_REQUEST:
		if (!(instance->flags & CBF_FAIL_REQUESTS))
			reply = dde_call(instance, XTYP_REQUEST, format, conversation, conversation->topic, item, NULL, 0, 0);
		if (reply == CBR_BLOCK)
			return FALSE;
		data = dde_find_data(reply);
		if (data && send_data(conversation, item, format, DDE_FREQUESTED | DDE_FRELEASE, data))
			GlobalDeleteAtom(item);
		else
			answer(conversation, 0, item);
		dde_took_data(reply);
		return TRUE;
	case WM_DDE_ADVISE:
		options = GlobalLock((HGLOBAL)first);
		if (options) {
			flags = options[0];
			format = options[1];
			GlobalUnlock((HGLOBAL)first);
			if (!(instance->flags & CBF_FAIL_ADVISES))
				reply = dde_call(instance, XTYP_ADVSTART, format, conversation, conversation->topic, item, NULL, 0, 0);
		}
		if (reply == CBR_BLOCK)
			return FALSE;
		at = find_link(conversation, item, format);
		link = reply ? *at : NULL;
		if (reply && !link && (link = dde_allocate(sizeof *link))) {
			link->item = dde_copy_atom(item);
			link->format = format;
			*at = link;
		}
		if (link) {
			link->options = flags;
			conversation->status |= ST_ADVISE;
			/* The options are the server's to free once it takes the link. */
			GlobalFree((HGLOBAL)first);
		}
		FreeDDElParam(message, lparam);
		answer(conversation, link ? DDE_FACK : 0, item);
		return TRUE;
	case WM_DDE_UNADVISE:
		/* No item stands for every link, no format for every format of the item. */
		for (at = &conversation->links; *at;) {
			link = *at;
			if ((item && link->item != item) || (format && link->format != format)) {
				at = &link->next;
				continue;
			}
			*at = link->next;
			status = DDE_FACK;
			dde_call(instance, XTYP_ADVSTOP, link->format, conversation, conversation->topic, link->item, NULL, 0, 0);
			GlobalDeleteAtom(link->item);
			dde_free(link);
			at = &conversation->links;
		}
		if (!conversation->links)
			conversation->status &= ~ST_ADVISE;
		answer(conversation, status, item);
		return TRUE;
	case WM_DDE_POKE:
		options = first ? GlobalLock((HGLOBAL)first) : NULL;
		if (options) {
			flags = options[0];
			format = options[1];
			data = dde_make_data(instance->id, options + 2, (DWORD)GlobalSize((HGLOBAL)first) - 2 * sizeof(WORD), 0, (HSZ)second, format, 0);
			GlobalUnlock((HGLOBAL)first);
		}
		if (data && !(instance->flags & CBF_FAIL_POKES)) {
			data->received = TRUE;
			reply = dde_call(instance, XTYP_POKE, format, conversation, conversation->topic, item, data, 0, 0);
		}
		dde_drop_data(data);
		if (reply == CBR_BLOCK)
			return FALSE;
		if (flags & DDE_FRELEASE)
			GlobalFree((HGLOBAL)first);
		FreeDDElParam(message, lparam);
		answer(conversation, (WORD)(ULONG_PTR)reply, item);
		return TRUE;
	case WM_DDE_EXECUTE:
		options = second ? GlobalLock((HGLOBAL)second) : NULL;
		if (options) {
			data = command_data(instance, (const BYTE *)options, (DWORD)GlobalSize((HGLOBAL)second));
			GlobalUnlock((HGLOBAL)second);
		}
		if (data && !(instance->flags & CBF_FAIL_EXECUTES)) {
			data->received = TRUE;
			reply = dde_call(instance, XTYP_EXECUTE, 0, conversation, conversation->topic, 0, data, 0, 0);
		}
		dde_drop_data(data);
		if (reply == CBR_BLOCK)
			return FALSE;
		answer(conversation, (WORD)(ULONG_PTR)reply, second);
		return TRUE;
	}
	return TRUE;
}

static void hold(struct conversation *conversation, UINT message, LPARAM lparam, BOOL first)
{
	struct held_message *held = dde_allocate(sizeof *held), **at = &conversation->held;
	if (!held)
		return;
	held->message = message;
	held->lparam = lparam;
	while (!first && *at)
		at = &(*at)->next;
	held->next = *at;
	*at = held;
}

void dde_serve(struct conversation *conversation, UINT message, LPARAM lparam)
{
	if (conversation->closed)
		return;
	if (conversation->blocked || conversation->held) {
		hold(conversation, message, lparam, FALSE);
		return;
	}
	if (!serve_now(conversation, message, lparam)) {
		conversation->blocked = TRUE;
		conversation->status |= ST_BLOCKED;
		hold(conversation, message, lparam, TRUE);
	}
}

/* Serves what waited while the callback was disabled, until the program blocks it again. */
void dde_replay(struct conversation *conversation)
{
	struct held_message *held;
	++conversation->uses;
	while (!conversation->blocked && !conversation->closed && (held = conversation->held)) {
		conversation->held = held->next;
		if (conversation->block_next) {
			conversation->blocked = TRUE;
			conversation->block_next = FALSE;
		}
		if (!serve_now(conversation, held->message, held->lparam)) {
			conversation->blocked = TRUE;
			hold(conversation, held->message, held->lparam, TRUE);
		}
		dde_free(held);
	}
	if (conversation->blocked)
		conversation->status |= ST_BLOCKED;
	dde_release_conversation(conversation);
}

/* One update: the program is asked for the data unless the client only wants to know that it changed. */
static void update(struct conversation *conversation, struct link *link, UINT left)
{
	struct instance *instance = conversation->instance;
	HDDEDATA reply;
	struct data *data = NULL;
	WORD flags = DDE_FRELEASE;
	if (link->waiting) {
		link->again = TRUE;
		return;
	}
	if (link->options & DDE_FACKREQ)
		flags |= DDE_FACKREQ;
	if (link->options & DDE_FDEFERUPD) {
		send_data(conversation, link->item, link->format, flags, NULL);
		return;
	}
	reply = dde_call(instance, XTYP_ADVREQ, link->format, conversation, conversation->topic, link->item, NULL, left, 0);
	data = dde_find_data(reply);
	if (data && send_data(conversation, link->item, link->format, flags, data))
		link->waiting = (flags & DDE_FACKREQ) != 0;
	dde_took_data(reply);
}

void dde_update_answered(struct conversation *conversation, ATOM item)
{
	struct link *link;
	for (link = conversation->links; link; link = link->next)
		if (link->item == item && link->waiting)
			break;
	GlobalDeleteAtom(item);
	if (!link)
		return;
	link->waiting = FALSE;
	if (link->again) {
		link->again = FALSE;
		update(conversation, link, 0);
	}
}

BOOL WINAPI DdePostAdvise(DWORD id, HSZ topic, HSZ item)
{
	struct instance *instance = dde_instance(id);
	struct conversation *conversation, *next;
	struct link *link, *following;
	UINT left = 0;
	if (!instance)
		return FALSE;
#define WANTED(link) ((!topic || conversation->topic == (ATOM)(ULONG_PTR)topic) && (!item || (link)->item == (ATOM)(ULONG_PTR)item) && !conversation->closed)
	for (conversation = instance->conversations; conversation; conversation = conversation->next)
		for (link = conversation->links; link; link = link->next)
			if (WANTED(link))
				++left;
	for (conversation = instance->conversations; conversation; conversation = next) {
		++conversation->uses;
		for (link = conversation->links; link; link = following) {
			following = link->next;
			if (WANTED(link))
				update(conversation, link, left ? --left : 0);
		}
		next = conversation->next;
		dde_release_conversation(conversation);
	}
#undef WANTED
	return TRUE;
}

BOOL WINAPI DdeEnableCallback(DWORD id, HCONV handle, UINT command)
{
	struct instance *instance = dde_instance(id);
	struct conversation *conversation, *next, *only = handle ? dde_conversation(handle) : NULL;
	BOOL waiting = FALSE;
	if (!instance || (handle && !only)) {
		if (instance)
			instance->error = DMLERR_INVALIDPARAMETER;
		return FALSE;
	}
	for (conversation = instance->conversations; conversation; conversation = next) {
		if (only && conversation != only) {
			next = conversation->next;
			continue;
		}
		++conversation->uses;
		if (command == EC_QUERYWAITING) {
			waiting |= conversation->held != NULL;
		} else if (command == EC_DISABLE) {
			conversation->blocked = TRUE;
			conversation->status |= ST_BLOCKED;
		} else {
			conversation->blocked = FALSE;
			conversation->block_next = command == EC_ENABLEONE;
			conversation->status &= ~ST_BLOCKED;
			dde_replay(conversation);
		}
		next = conversation->next;
		dde_release_conversation(conversation);
	}
	return command == EC_QUERYWAITING ? waiting : TRUE;
}

BOOL WINAPI DdeImpersonateClient(HCONV handle)
{
	const struct conversation *conversation = dde_conversation(handle);
	return conversation && !conversation->client;
}
