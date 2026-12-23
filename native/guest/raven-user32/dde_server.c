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
