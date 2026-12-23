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

HCONVLIST WINAPI DdeConnectList(DWORD id, HSZ service, HSZ topic, HCONVLIST list, PCONVCONTEXT context)
{
	struct instance *instance = dde_instance(id);
	struct conversation *each, *other, *next;
	const struct port *port;
	if (!instance)
		return NULL;
	each = connect_to(instance, service, topic, context, TRUE);
	if (!each)
		return list && next_in_list(list, NULL) ? list : NULL;
	port = each->port;
	if (!list)
		list = (HCONVLIST)(ULONG_PTR)(0x10000 + InterlockedIncrement(&last_list));
	for (each = instance->conversations; each; each = next) {
		next = each->next;
		if (each->port != port || each->closed)
			continue;
		/* A list that is asked again keeps the conversations it has, one with each service and topic of a server. */
		for (other = instance->conversations; other; other = other->next)
			if (other->list == list && !other->closed && other->service == each->service && other->topic == each->topic &&
				GetWindowThreadProcessId(other->peer, NULL) == GetWindowThreadProcessId(each->peer, NULL))
				break;
		if (other) {
			dde_end_conversation(each, TRUE, DMLERR_NO_CONV_ESTABLISHED);
			continue;
		}
		each->list = list;
		each->status |= ST_INLIST;
	}
	return list;
}

HCONV WINAPI DdeQueryNextServer(HCONVLIST list, HCONV previous) { return list ? (HCONV)next_in_list(list, (struct conversation *)previous) : NULL; }

BOOL WINAPI DdeDisconnectList(HCONVLIST list)
{
	struct conversation *conversation = list ? next_in_list(list, NULL) : NULL;
	if (!conversation)
		return FALSE;
	do
		dde_end_conversation(conversation, TRUE, DMLERR_NO_CONV_ESTABLISHED);
	while ((conversation = next_in_list(list, NULL)));
	return TRUE;
}

/* ---- transactions ---- */

static void drop_transaction(struct conversation *conversation, struct transaction *transaction)
{
	struct transaction **at;
	for (at = &conversation->transactions; *at && *at != transaction; at = &(*at)->next)
		;
	if (*at)
		*at = transaction->next;
	GlobalDeleteAtom(transaction->item);
	dde_free(transaction);
}

/* The end of a transaction: a synchronous one is waited for by its caller, any other is told to the program. */
static void finish(struct conversation *conversation, struct transaction *transaction, struct data *result, UINT error)
{
	transaction->done = TRUE;
	transaction->error = error;
	transaction->result = result;
	conversation->error = error;
	if (transaction->synchronous)
		return;
	if (error)
		conversation->instance->error = error;
	/* No data stands for a failure; a transaction other than a request has TRUE for one that went well. */
	dde_call(conversation->instance, XTYP_XACT_COMPLETE, transaction->format, conversation, conversation->topic, transaction->item,
		result ? result : (struct data *)(ULONG_PTR)(error == DMLERR_NO_ERROR), transaction->id, transaction->status);
	dde_drop_data(result);
	drop_transaction(conversation, transaction);
}

void dde_fail_transactions(struct conversation *conversation, UINT error)
{
	struct transaction *transaction;
	for (;;) {
		for (transaction = conversation->transactions; transaction && transaction->done; transaction = transaction->next)
			;
		if (!transaction)
			return;
		finish(conversation, transaction, NULL, error);
	}
}

/* The server took a transaction or refused it. Its command, options or data come back with a refusal and go here. */
void dde_answered(struct conversation *conversation, WORD status, UINT_PTR second)
{
	struct transaction *transaction;
	for (transaction = conversation->transactions; transaction; transaction = transaction->next) {
		if (transaction->done)
			continue;
		if (transaction->type == XTYP_EXECUTE ? second == (UINT_PTR)transaction->memory : transaction->item == (ATOM)second)
			break;
	}
	/* An answer that came too late: its caller has gone, and what it brings back goes here. */
	if (!transaction) {
		if (second > 0xffff)
			GlobalFree((HGLOBAL)second);
		else
			GlobalDeleteAtom((ATOM)second);
		return;
	}
	if (transaction->type != XTYP_EXECUTE)
		GlobalDeleteAtom((ATOM)second);
	else
		GlobalFree(transaction->memory);
	transaction->status = status;
	if (transaction->type == XTYP_ADVSTART && !(status & DDE_FACK))
		GlobalFree(transaction->memory);
	if (status & DDE_FACK) {
		if (transaction->type == XTYP_ADVSTART)
			++conversation->advises;
		else if (transaction->type == XTYP_ADVSTOP && conversation->advises)
			--conversation->advises;
		conversation->status = conversation->advises ? conversation->status | ST_ADVISE : conversation->status & ~ST_ADVISE;
	}
	/* A server takes a request by sending its data, so an answer to one is always a refusal. */
	finish(conversation, transaction, NULL, status & DDE_FBUSY ? DMLERR_BUSY :
		status & DDE_FACK && transaction->type != XTYP_REQUEST ? DMLERR_NO_ERROR : DMLERR_NOTPROCESSED);
}

/* Data of the server: what a request asked for, or an update of a linked item, without data when the link only tells of changes. */
void dde_received(struct conversation *conversation, HGLOBAL memory, ATOM item)
{
	const WORD *header = memory ? GlobalLock(memory) : NULL;
	struct transaction *transaction = NULL;
	struct data *data = NULL;
	WORD flags = 0, status = DDE_FACK;
	UINT format = 0;
	HDDEDATA reply;
	if (header) {
		const SIZE_T size = GlobalSize(memory);
		flags = header[0];
		format = header[1];
		data = dde_make_data(conversation->instance->id, header + 2, size > 4 ? (DWORD)size - 4 : 0, 0, (HSZ)(ULONG_PTR)item, format, 0);
		GlobalUnlock(memory);
		if (data)
			data->received = TRUE;
		if (flags & DDE_FRELEASE)
			GlobalFree(memory);
		for (transaction = conversation->transactions; transaction; transaction = transaction->next)
			if (!transaction->done && transaction->type == XTYP_REQUEST && transaction->item == item && transaction->format == format)
				break;
	}
	if (transaction && ((flags & DDE_FREQUESTED) || !conversation->advises)) {
		transaction->status = DDE_FACK;
		finish(conversation, transaction, data, data ? DMLERR_NO_ERROR : DMLERR_MEMORY_ERROR);
	} else if (flags & DDE_FREQUESTED) {
		dde_drop_data(data);
	} else {
		reply = dde_call(conversation->instance, XTYP_ADVDATA, format, conversation, conversation->topic, item, data, 0, 0);
		dde_drop_data(data);
		status = (WORD)(ULONG_PTR)reply;
	}
	if (flags & DDE_FACKREQ) {
		const LPARAM lparam = PackDDElParam(WM_DDE_ACK, status, item);
		if (dde_post(conversation, WM_DDE_ACK, lparam))
			return;
		FreeDDElParam(WM_DDE_ACK, lparam);
	}
	GlobalDeleteAtom(item);
}

/* Posts the message of a transaction. What the server does not take over when it cannot be posted is freed here. */
static BOOL start(struct conversation *conversation, struct transaction *transaction, UINT flags, const void *bytes, DWORD size)
{
	UINT message = 0;
	LPARAM lparam = 0;
	ATOM item = transaction->type == XTYP_EXECUTE ? 0 : dde_copy_atom(transaction->item);
	switch (transaction->type) {
	case XTYP_REQUEST:
		message = WM_DDE_REQUEST;
		lparam = MAKELPARAM(transaction->format, item);
		break;
	case XTYP_ADVSTOP:
		message = WM_DDE_UNADVISE;
		lparam = MAKELPARAM(transaction->format, item);
		break;
	case XTYP_ADVSTART:
		message = WM_DDE_ADVISE;
		transaction->memory = dde_share((flags & XTYPF_NODATA ? DDE_FDEFERUPD : 0) | (flags & XTYPF_ACKREQ ? DDE_FACKREQ : 0), transaction->format, NULL, 0);
		break;
	case XTYP_POKE:
		message = WM_DDE_POKE;
		transaction->memory = dde_share(DDE_FRELEASE, transaction->format, bytes, size);
		break;
	case XTYP_EXECUTE:
		message = WM_DDE_EXECUTE;
		transaction->memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, size ? size : 1);
		if (transaction->memory) {
			CopyMemory(GlobalLock(transaction->memory), bytes, size);
			GlobalUnlock(transaction->memory);
		}
		lparam = (LPARAM)transaction->memory;
		break;
	}
	if (message == WM_DDE_ADVISE || message == WM_DDE_POKE)
		lparam = transaction->memory ? PackDDElParam(message, (UINT_PTR)transaction->memory, item) : 0;
	if (lparam && dde_post(conversation, message, lparam))
		return TRUE;
	GlobalDeleteAtom(item);
	if (lparam)
		FreeDDElParam(message, lparam);
	GlobalFree(transaction->memory);
	return FALSE;
}

/* Lets the thread's windows work until the server answered; what ends the program is kept for its own loop. */
static void wait_for(const struct transaction *transaction, DWORD timeout)
{
	const DWORD began = GetTickCount();
	BOOL quit = FALSE;
	int code = 0;
	MSG message;
	while (!transaction->done) {
		while (!transaction->done && PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
			if (message.message == WM_QUIT) {
				quit = TRUE;
				code = (int)message.wParam;
			} else if (!CallMsgFilterW(&message, MSGF_DDEMGR)) {
				TranslateMessage(&message);
				DispatchMessageW(&message);
			}
		}
		if (transaction->done || GetTickCount() - began >= timeout)
			break;
		MsgWaitForMultipleObjects(0, NULL, FALSE, timeout - (GetTickCount() - began), QS_ALLINPUT);
	}
	if (quit)
		PostQuitMessage(code);
}

static UINT timeout_error(UINT type)
{
	switch (type) {
	case XTYP_ADVSTART: return DMLERR_ADVACKTIMEOUT;
	case XTYP_ADVSTOP: return DMLERR_UNADVACKTIMEOUT;
	case XTYP_EXECUTE: return DMLERR_EXECACKTIMEOUT;
	case XTYP_POKE: return DMLERR_POKEACKTIMEOUT;
	}
	return DMLERR_DATAACKTIMEOUT;
}

HDDEDATA WINAPI DdeClientTransaction(LPBYTE bytes, DWORD size, HCONV handle, HSZ item, UINT format, UINT type, DWORD timeout, LPDWORD result)
{
	struct conversation *conversation = dde_conversation(handle);
	struct transaction *transaction;
	struct data *given = NULL;
	HDDEDATA answer = NULL;
	const UINT flags = type & (XTYPF_NODATA | XTYPF_ACKREQ);
	type &= ~flags;
	if (!conversation)
		return NULL;
	if (!conversation->client || (type != XTYP_REQUEST && type != XTYP_ADVSTART && type != XTYP_ADVSTOP && type != XTYP_POKE && type != XTYP_EXECUTE) ||
		(type != XTYP_EXECUTE && type != XTYP_ADVSTOP && (!item || !format)))
		return (HDDEDATA)refuse(conversation, DMLERR_INVALIDPARAMETER);
	/* A callback that waited here would keep the answer from coming. */
	if (timeout != TIMEOUT_ASYNC && conversation->instance->depth)
		return (HDDEDATA)refuse(conversation, DMLERR_REENTRANCY);
	/* A length of all ones says that the bytes are a data handle, which goes with the transaction. */
	if ((type == XTYP_POKE || type == XTYP_EXECUTE) && size == (DWORD)-1) {
		given = dde_find_data((HDDEDATA)bytes);
		if (!given)
			return (HDDEDATA)refuse(conversation, DMLERR_INVALIDPARAMETER);
		bytes = given->bytes;
		size = given->size;
	}
	transaction = dde_allocate(sizeof *transaction);
	if (!transaction)
		return (HDDEDATA)refuse(conversation, DMLERR_MEMORY_ERROR);
	transaction->id = ++conversation->instance->next_transaction;
	transaction->type = type;
	transaction->format = type == XTYP_EXECUTE ? 0 : format;
	transaction->item = type == XTYP_EXECUTE ? 0 : dde_copy_atom((ATOM)(ULONG_PTR)item);
	transaction->synchronous = timeout != TIMEOUT_ASYNC;
	{
		struct transaction **at = &conversation->transactions;
		while (*at)
			at = &(*at)->next;
		*at = transaction;
	}
	if (!start(conversation, transaction, flags, bytes, size)) {
		drop_transaction(conversation, transaction);
		dde_took_data((HDDEDATA)given);
		return (HDDEDATA)refuse(conversation, DMLERR_POSTMSG_FAILED);
	}
	dde_took_data((HDDEDATA)given);
	if (timeout == TIMEOUT_ASYNC) {
		if (result)
			*result = transaction->id;
		return (HDDEDATA)TRUE;
	}
	++conversation->uses;
	wait_for(transaction, timeout);
	if (!transaction->done) {
		transaction->error = timeout_error(type);
		conversation->error = transaction->error;
	}
	if (result)
		*result = transaction->status;
	if (transaction->error)
		conversation->instance->error = transaction->error;
	else
		answer = type == XTYP_REQUEST ? (HDDEDATA)transaction->result : (HDDEDATA)TRUE;
	drop_transaction(conversation, transaction);
	dde_release_conversation(conversation);
	return answer;
}

static struct transaction *find_transaction(struct conversation *conversation, DWORD id)
{
	struct transaction *transaction;
	for (transaction = conversation->transactions; transaction && transaction->id != id; transaction = transaction->next)
		;
	return transaction;
}

/* Forgets transactions that were not waited for: one, all of a conversation, or all of the instance. */
BOOL WINAPI DdeAbandonTransaction(DWORD id, HCONV handle, DWORD number)
{
	struct instance *instance = dde_instance(id);
	struct conversation *conversation, *only = handle ? dde_conversation(handle) : NULL;
	struct transaction *transaction, *next;
	BOOL found = FALSE;
	if (!instance)
		return FALSE;
	if (handle && !only) {
		instance->error = DMLERR_INVALIDPARAMETER;
		return FALSE;
	}
	for (conversation = instance->conversations; conversation; conversation = conversation->next) {
		if (only && conversation != only)
			continue;
		for (transaction = conversation->transactions; transaction; transaction = next) {
			next = transaction->next;
			if (transaction->synchronous || (number && transaction->id != number))
				continue;
			drop_transaction(conversation, transaction);
			found = TRUE;
		}
	}
	if (number && !found)
		instance->error = DMLERR_UNFOUND_QUEUE_ID;
	return !number || found;
}

/* ---- what a program may ask of a conversation ---- */

UINT WINAPI DdeQueryConvInfo(HCONV handle, DWORD number, PCONVINFO info)
{
	struct conversation *conversation = dde_conversation(handle);
	const struct transaction *transaction = NULL;
	const struct port *partner;
	CONVINFO made = {0};
	DWORD size;
	if (!conversation || !info || info->cb < sizeof info->cb)
		return 0;
	if (number && number != QID_SYNC) {
		transaction = find_transaction(conversation, number);
		if (!transaction) {
			refuse(conversation, DMLERR_UNFOUND_QUEUE_ID);
			return 0;
		}
	}
	size = info->cb < sizeof made ? info->cb : sizeof made;
	made.cb = size;
	made.hUser = transaction ? transaction->user : conversation->user;
	partner = dde_port(conversation->peer);
	if (partner)
		for (struct conversation *other = partner->instance->conversations; other; other = other->next)
			if (other->port == partner && other->peer == conversation->port->window && !other->closed)
				made.hConvPartner = (HCONV)other;
	made.hszSvcPartner = (HSZ)(ULONG_PTR)conversation->service;
	made.hszServiceReq = (HSZ)(ULONG_PTR)conversation->requested;
	made.hszTopic = (HSZ)(ULONG_PTR)conversation->topic;
	if (transaction) {
		made.hszItem = (HSZ)(ULONG_PTR)transaction->item;
		made.wFmt = transaction->format;
		made.wType = transaction->type;
	}
	made.wStatus = conversation->status;
	made.wConvst = !transaction ? XST_CONNECTED : transaction->type == XTYP_REQUEST ? XST_REQSENT : transaction->type == XTYP_POKE ? XST_POKESENT :
		transaction->type == XTYP_EXECUTE ? XST_EXECSENT : transaction->type == XTYP_ADVSTART ? XST_ADVSENT : XST_UNADVSENT;
	made.wLastError = conversation->error;
	made.hConvList = conversation->list;
	made.ConvCtxt = conversation->context;
	made.hwnd = conversation->port->window;
	made.hwndPartner = conversation->peer;
	CopyMemory(info, &made, size);
	return size;
}

BOOL WINAPI DdeSetUserHandle(HCONV handle, DWORD number, DWORD_PTR user)
{
	struct conversation *conversation = dde_conversation(handle);
	struct transaction *transaction;
	if (!conversation)
		return FALSE;
	if (!number || number == QID_SYNC) {
		conversation->user = user;
		return TRUE;
	}
	transaction = find_transaction(conversation, number);
	if (!transaction) {
		refuse(conversation, DMLERR_UNFOUND_QUEUE_ID);
		return FALSE;
	}
	transaction->user = user;
	return TRUE;
}
