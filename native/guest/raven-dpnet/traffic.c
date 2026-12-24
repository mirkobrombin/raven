/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: the messages of the program, from the moment they are sent until somebody has dealt with them. */
#include "session.h"

/* ---- what arrives ---- */

static parcel **parcel_at(session *self, DPNHANDLE handle)
{
	parcel **link = &self->parcels;
	while (*link && (*link)->handle != handle)
		link = &(*link)->next;
	return link;
}

HRESULT return_parcel(session *self, DPNHANDLE handle)
{
	parcel **const place = parcel_at(self, handle), *const gone = *place;
	if (!gone)
		return DPNERR_INVALIDHANDLE;
	*place = gone->next;
	if (gone->answers) {
		const entry *const from = player_of(self, gone->from);
		if (from && from == self->own)
			processed(self, gone->number, DPN_OK);
		else if (from && from->line) {
			letter made;
			start_letter(&made, IS_PROCESSED);
			put_number(&made, gone->number);
			say(self, from->line, &made);
			drop_letter(&made);
		}
	}
	give_back(gone->bytes);
	give_back(gone);
	return DPN_OK;
}

void drop_parcels(session *self)
{
	while (self->parcels) {
		self->parcels->answers = FALSE;
		return_parcel(self, self->parcels->handle);
	}
}

/* The program may keep the data, and return it later or already have done so. */
static void after_receive(session *self, telling *one, HRESULT answer)
{
	if (answer != DPNSUCCESS_PENDING)
		return_parcel(self, one->what.receive.hBufferHandle);
}

void receive(session *self, entry *from, const void *bytes, DWORD size, DWORD flags, BOOL answers, DWORD number)
{
	telling *const one = from ? new_telling(DPN_MSGID_RECEIVE, sizeof one->what.receive) : NULL;
	parcel *const made = one ? make_room(sizeof *made) : NULL;
	if (made)
		made->bytes = make_room(size ? size : 1);
	if (!made || !made->bytes) {
		give_back(made);
		give_back(one);
		return;
	}
	memcpy(made->bytes, bytes, size);
	if (!++self->last_handle || self->last_handle == INFINITE)
		self->last_handle = 1;
	made->handle = self->last_handle;
	made->from = from->id;
	made->answers = answers;
	made->number = number;
	made->next = self->parcels;
	self->parcels = made;
	one->player = from;
	one->after = after_receive;
	one->what.receive.dpnidSender = from->id;
	one->what.receive.pReceiveData = made->bytes;
	one->what.receive.dwReceiveDataSize = size;
	one->what.receive.hBufferHandle = made->handle;
	one->what.receive.dwReceiveFlags = flags;
	tell(self, one);
}

void line_heard(line *from, const BYTE *bytes, DWORD size, DWORD flags)
{
	session *const self = from->owner;
	const link *const at = from->context;
	if (flags & LINE_USER_1)
		hear_core(self, from, bytes, size);
	else if (at->player && (self->state == PLAYS || self->state == HOSTS))
		receive(self, at->player, bytes, size, (flags & LINE_RELIABLE ? DPNRECEIVE_GUARANTEED : 0) | (flags & LINE_COALESCED ? DPNRECEIVE_COALESCED : 0),
			FALSE, 0);
}

/* ---- what was sent ---- */

void piece_done(session *self, operation *what, HRESULT status)
{
	if (FAILED(status))
		what->status = status;
	if (!--what->left)
		end_operation(self, what, what->status);
}

static promise **promise_of(session *self, const operation *what, const line *to)
{
	promise **link = &self->promises;
	while (*link && ((*link)->what != what || (*link)->line != to))
		link = &(*link)->next;
	return link;
}

static void end_promise(session *self, promise **place, HRESULT status)
{
	promise *const gone = *place;
	*place = gone->next;
	piece_done(self, gone->what, status);
	give_back(gone);
}

void processed(session *self, DWORD number, HRESULT status)
{
	promise **link = &self->promises;
	while (*link && (*link)->number != number)
		link = &(*link)->next;
	if (*link)
		end_promise(self, link, status);
}

void break_promises(session *self, const line *gone, HRESULT status)
{
	promise **link = &self->promises;
	while (*link)
		if ((*link)->line == gone)
			end_promise(self, link, status);
		else
			link = &(*link)->next;
}

void line_sent(line *to, sending *message, HRESULT status)
{
	session *const self = to->owner;
	operation *const what = message->context;
	/* The answer of the program there may come first, and the operation is gone then. */
	promise **const place = message->kind == SENT_PROMISED ? promise_of(self, what, to) : NULL;
	if (message->kind == SENT_DATA || (place && *place)) {
		what->rtt = message->rtt;
		what->retries = message->retries;
	}
	if (message->kind == SENT_DATA)
		piece_done(self, what, status);
	else if (place && *place && FAILED(status))
		end_promise(self, place, status);
	give_back(message->bytes);
	give_back(message);
}

/* ---- sending ---- */

/* The number of the promise that somebody will say the message was dealt with; 0 without memory. */
static DWORD promise_to(session *self, operation *what, line *to)
{
	promise *const made = make_room(sizeof *made);
	if (!made)
		return 0;
	if (!++self->last_promise)
		++self->last_promise;
	*made = (promise){self->promises, self->last_promise, to, what};
	self->promises = made;
	return made->number;
}

static void send_to_line(session *self, line *to, operation *what, const BYTE *bytes, DWORD size, DWORD patience, DWORD flags)
{
	const BOOL answers = (flags & DPNSEND_COMPLETEONPROCESS) != 0;
	const DWORD number = answers ? promise_to(self, what, to) : 0, head[2] = {ASKS_PROCESSED, number}, ahead = answers ? sizeof head : 0;
	sending *const made = make_room(sizeof *made);
	if (made)
		made->bytes = make_room(size + ahead + 1);
	if (!made || !made->bytes || (answers && !number)) {
		if (made)
			give_back(made->bytes);
		give_back(made);
		if (number)
			processed(self, number, DPNERR_OUTOFMEMORY);
		else
			piece_done(self, what, DPNERR_OUTOFMEMORY);
		return;
	}
	memcpy(made->bytes, head, ahead);
	memcpy(made->bytes + ahead, bytes, size);
	made->size = size + ahead;
	made->flags = answers ? LINE_RELIABLE | LINE_IN_ORDER | LINE_USER_1 : (flags & DPNSEND_GUARANTEED ? LINE_RELIABLE : 0) |
		(flags & DPNSEND_NONSEQUENTIAL ? 0 : LINE_IN_ORDER);
	made->kind = answers ? SENT_PROMISED : SENT_DATA;
	made->context = what;
	made->may_expire = patience && patience != INFINITE;
	made->expires = GetTickCount() + patience;
	send_on_line(to, made, flags & DPNSEND_PRIORITY_HIGH ? PRIORITY_HIGH : flags & DPNSEND_PRIORITY_LOW ? PRIORITY_LOW : PRIORITY_NORMAL);
}

static void send_to_entry(session *self, entry *to, operation *what, const BYTE *bytes, DWORD size, DWORD patience, DWORD flags)
{
	const DWORD shown = flags & DPNSEND_GUARANTEED ? DPNRECEIVE_GUARANTEED : 0;
	if (to != self->own) {
		if (!to->line)
			return;
		++what->left;
		send_to_line(self, to->line, what, bytes, size, patience, flags);
	} else if (!(flags & DPNSEND_NOLOOPBACK)) {
		const BOOL answers = (flags & DPNSEND_COMPLETEONPROCESS) != 0;
		DWORD number = 0;
		if (answers) {
			++what->left;
			if (!(number = promise_to(self, what, NULL)))
				piece_done(self, what, DPNERR_OUTOFMEMORY);
		}
		receive(self, to, bytes, size, shown, number != 0, number);
	}
}

static BYTE *gather(const DPN_BUFFER_DESC *buffers, DWORD count, DWORD *size)
{
	DWORD index;
	BYTE *made, *at;
	for (*size = 0, index = 0; index < count; ++index)
		*size += buffers[index].dwBufferSize;
	if ((at = made = make_room(*size + 1)))
		for (index = 0; index < count; at += buffers[index++].dwBufferSize)
			memcpy(at, buffers[index].pBufferData, buffers[index].dwBufferSize);
	return made;
}

static HRESULT check_send(const session *self, const DPN_BUFFER_DESC *buffers, DWORD count, const DPNHANDLE *handle, DWORD flags)
{
	DWORD index;
	if (!buffers || !count)
		return DPNERR_INVALIDPARAM;
	for (index = 0; index < count; ++index)
		if (buffers[index].dwBufferSize && !buffers[index].pBufferData)
			return DPNERR_INVALIDPOINTER;
	if (!(flags & DPNSEND_SYNC) && !(flags & DPNSEND_NOCOMPLETE) && !handle)
		return DPNERR_INVALIDPARAM;
	if ((flags & DPNSEND_PRIORITY_LOW && flags & DPNSEND_PRIORITY_HIGH) || (flags & DPNSEND_NOCOMPLETE && flags & (DPNSEND_NOCOPY | DPNSEND_COMPLETEONPROCESS)) ||
		(flags & DPNSEND_COMPLETEONPROCESS && !(flags & DPNSEND_GUARANTEED)))
		return DPNERR_INVALIDFLAGS;
	if (!self->handler)
		return DPNERR_UNINITIALIZED;
	return self->state == JOINS ? DPNERR_CONNECTING : (self->state != PLAYS && self->state != HOSTS) || !self->own ? DPNERR_NOCONNECTION : DPN_OK;
}

HRESULT session_send(session *self, DPNID to, const DPN_BUFFER_DESC *buffers, DWORD count, DWORD patience, void *context, DPNHANDLE *handle, DWORD flags)
{
	const BOOL waits = (flags & DPNSEND_SYNC) != 0;
	entry *target, *one;
	const membership *each;
	operation *what;
	HRESULT status;
	DWORD size;
	BYTE *bytes;
	EnterCriticalSection(&self->lock);
	/* A client talks to nobody but the server. */
	target = self->role == IS_CLIENT ? self->host : entry_of(self, to);
	if (SUCCEEDED(status = check_send(self, buffers, count, handle, flags)) && to && !target)
		status = DPNERR_INVALIDPLAYER;
	if (FAILED(status)) {
		LeaveCriticalSection(&self->lock);
		return status;
	}
	bytes = gather(buffers, count, &size);
	what = bytes ? new_operation(self, DOES_SEND, context, waits) : NULL;
	if (!what) {
		LeaveCriticalSection(&self->lock);
		give_back(bytes);
		return DPNERR_OUTOFMEMORY;
	}
	what->quiet = !waits && flags & DPNSEND_NOCOMPLETE;
	what->guaranteed = (flags & DPNSEND_GUARANTEED) != 0;
	if (flags & DPNSEND_NOCOPY && (what->buffers = copy_bytes(buffers, count * sizeof *buffers)))
		what->buffer_count = count;
	if (handle)
		*handle = waits ? 0 : what->handle;
	what->left = 1;
	if (target && !(target->flags & ENTRY_GROUP))
		send_to_entry(self, target, what, bytes, size, patience, flags);
	else if (target) {
		for (each = self->memberships; each; each = each->next)
			if (each->group == target)
				send_to_entry(self, each->player, what, bytes, size, patience, flags);
	} else
		for (one = self->entries; one; one = one->next)
			if (!(one->flags & ENTRY_GROUP))
				send_to_entry(self, one, what, bytes, size, patience, flags);
	give_back(bytes);
	piece_done(self, what, DPN_OK);
	SetEvent(self->wakes);
	return leave_operation(self, waits ? what : NULL);
}
