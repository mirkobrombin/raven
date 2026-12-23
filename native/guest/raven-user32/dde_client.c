/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dde_private.h"

static HCONV refuse(struct conversation *conversation, UINT error)
{
	conversation->error = error;
	conversation->instance->error = error;
	return NULL;
}

/* ---- opening and closing ---- */

/* Asks every window for a conversation. The servers answer while the message is with them; `all` keeps each that does, not the first. */
static struct conversation *connect_to(struct instance *instance, HSZ service, HSZ topic, const CONVCONTEXT *context, BOOL all)
{
	struct conversation *found = NULL, *each;
	struct port *port = dde_open_port(instance);
	DWORD_PTR answer;
	if (!port)
		return NULL;
	port->found = &found;
	port->service = service;
	port->all = all;
	SendMessageTimeoutW(HWND_BROADCAST, WM_DDE_INITIATE, (WPARAM)port->window, MAKELPARAM(service, topic), SMTO_ABORTIFHUNG, 1000, &answer);
	port->found = NULL;
	if (!port->conversations) {
		DestroyWindow(port->window);
		dde_free(port);
		instance->error = DMLERR_NO_CONV_ESTABLISHED;
		return NULL;
	}
	for (each = instance->conversations; each; each = each->next)
		if (each->port == port) {
			const struct port *partner = dde_port(each->peer);
			if (partner && partner->instance == instance)
				each->status |= ST_ISSELF;
			if (context)
				CopyMemory(&each->context, context, context->cb < sizeof *context ? context->cb : sizeof *context);
		}
	return found;
}

HCONV WINAPI DdeConnect(DWORD id, HSZ service, HSZ topic, PCONVCONTEXT context)
{
	struct instance *instance = dde_instance(id);
	return instance ? (HCONV)connect_to(instance, service, topic, context, FALSE) : NULL;
}

BOOL WINAPI DdeDisconnect(HCONV handle)
{
	struct conversation *conversation = dde_conversation(handle);
	if (!conversation)
		return FALSE;
	dde_end_conversation(conversation, TRUE, DMLERR_NO_CONV_ESTABLISHED);
	return TRUE;
}

/* Opens a conversation that its server ended again, with the same names. */
HCONV WINAPI DdeReconnect(HCONV handle)
{
	struct conversation *old = NULL, *made;
	const struct conversation *live = dde_conversation(handle);
	/* A program calls this from the callback that tells it of the end, while the old conversation is still there. */
	if (!live)
		old = dde_ended_conversation(handle);
	if (!old || !old->client)
		return NULL;
	made = connect_to(old->instance, (HSZ)(ULONG_PTR)old->service, (HSZ)(ULONG_PTR)old->topic, &old->context, FALSE);
	if (made)
		made->user = old->user;
	return (HCONV)made;
}

/* ---- lists of conversations ---- */

static LONG last_list;

static struct conversation *next_in_list(HCONVLIST list, const struct conversation *previous)
{
	struct conversation *conversation = NULL;
	BOOL passed = previous == NULL;
	DWORD id = 0;
	/* The conversations of a list are all of one instance, the one whose thread made it. */
	for (struct instance *instance = dde_next_instance(NULL); instance; instance = dde_next_instance(instance))
		for (conversation = instance->conversations; conversation; conversation = conversation->next) {
			if (conversation->list == list && !conversation->closed && (!id || id == instance->id)) {
				if (passed)
					return conversation;
				id = instance->id;
			}
			if (conversation == previous)
				passed = TRUE;
		}
	return NULL;
}
