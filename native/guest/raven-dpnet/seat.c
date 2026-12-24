/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: the connections between a lobby and the programs it reached. */
#include "lobby.h"

enum { LARGEST_MESSAGE = 0x1000000 };

void open_office(office *self)
{
	self->references = 1;
	InitializeCriticalSection(&self->lock);
	InitializeCriticalSection(&self->calls);
}

/* Threads that still read from a seat hold the office. */
void free_office(office *self)
{
	DeleteCriticalSection(&self->lock);
	DeleteCriticalSection(&self->calls);
	give_back(self);
}

/* ---- the pipe ---- */

static BOOL move(seat *self, BOOL writes, void *bytes, DWORD size)
{
	const HANDLE done = writes ? self->writes : self->reads, both[] = {done, self->ends};
	while (size) {
		OVERLAPPED way = {.hEvent = done};
		const BOOL now = writes ? WriteFile(self->pipe, bytes, size, NULL, &way) : ReadFile(self->pipe, bytes, size, NULL, &way);
		DWORD moved = 0;
		if (!now && GetLastError() != ERROR_IO_PENDING)
			return FALSE;
		if (!now && WaitForMultipleObjects(2, both, FALSE, INFINITE) != WAIT_OBJECT_0)
			CancelIoEx(self->pipe, &way);
		if (!GetOverlappedResult(self->pipe, &way, &moved, TRUE) || !moved)
			return FALSE;
		bytes = (BYTE *)bytes + moved;
		size -= moved;
	}
	return TRUE;
}

HRESULT send_to_seat(seat *self, const letter *what)
{
	DWORD size = what->size;
	BOOL sent;
	if (what->failed)
		return DPNERR_OUTOFMEMORY;
	if (size > LARGEST_MESSAGE)
		return DPNERR_SENDTOOLARGE;
	EnterCriticalSection(&self->writing);
	sent = move(self, TRUE, &size, sizeof size) && move(self, TRUE, what->bytes, what->size);
	LeaveCriticalSection(&self->writing);
	return sent ? DPN_OK : DPNERR_CONNECTIONLOST;
}

/* ---- what the program hears ---- */

static HRESULT call(office *self, DWORD kind, void *message)
{
	PFNDPNMESSAGEHANDLER handler;
	HRESULT status = DPN_OK;
	EnterCriticalSection(&self->calls);
	EnterCriticalSection(&self->lock);
	handler = self->handler;
	LeaveCriticalSection(&self->lock);
	if (handler)
		status = handler(self->user, kind, message);
	LeaveCriticalSection(&self->calls);
	return status;
}

static DPL_CONNECTION_SETTINGS *shown_settings(const view *from)
{
	DPL_CONNECTION_SETTINGS *made;
	DWORD size = 0;
	if (show_settings(from, NULL, &size) != DPNERR_BUFFERTOOSMALL || !(made = make_room(size)))
		return NULL;
	if (FAILED(show_settings(from, made, &size))) {
		give_back(made);
		return NULL;
	}
	return made;
}

static void keep_settings(seat *self, const BYTE *bytes, DWORD size)
{
	BYTE *const kept = copy_bytes(bytes, size);
	EnterCriticalSection(&self->owner->lock);
	give_back(self->settings);
	self->settings = kept;
	self->settings_size = kept ? size : 0;
	LeaveCriticalSection(&self->owner->lock);
}

static void hear_settings(seat *self, const view *what, BOOL connects)
{
	DPL_CONNECTION_SETTINGS *const settings = shown_settings(what);
	const BYTE *data;
	DWORD size;
	keep_settings(self, what->bytes, what->size);
	if (connects) {
		data_beside(what, &data, &size);
		DPL_MESSAGE_CONNECT told = {sizeof told, self->handle, settings, size ? (void *)data : NULL, size, self->context};
		call(self->owner, DPL_MSGID_CONNECT, &told);
		self->context = told.pvConnectionContext;
		SetEvent(self->greeted);
	} else {
		DPL_MESSAGE_CONNECTION_SETTINGS told = {sizeof told, self->handle, settings, self->context};
		call(self->owner, DPL_MSGID_CONNECTION_SETTINGS, &told);
	}
	if (settings)
		drop_addresses(settings);
	give_back(settings);
}

/* FALSE when the other end says goodbye. */
static BOOL hear(seat *self, BYTE *bytes, DWORD size)
{
	const view what = {bytes, size};
	const DWORD kind = number_at(&what, 0);
	if (kind == LOBBY_CONNECTS || kind == LOBBY_SETTINGS)
		hear_settings(self, &what, kind == LOBBY_CONNECTS);
	else if (kind == LOBBY_DATA) {
		DPL_MESSAGE_RECEIVE told = {sizeof told, self->handle, bytes + 4, size - 4, self->context};
		call(self->owner, DPL_MSGID_RECEIVE, &told);
	} else if (kind == LOBBY_STATUS) {
		DPL_MESSAGE_SESSION_STATUS told = {sizeof told, self->handle, number_at(&what, 4), self->context};
		call(self->owner, DPL_MSGID_SESSION_STATUS, &told);
	}
	return kind != LOBBY_LEAVES;
}

static BOOL take_out(seat *self)
{
	seat **link;
	BOOL found;
	EnterCriticalSection(&self->owner->lock);
	for (link = &self->owner->seats; *link && *link != self; link = &(*link)->next)
		;
	if ((found = *link != NULL))
		*link = self->next;
	LeaveCriticalSection(&self->owner->lock);
	return found;
}

static DWORD WINAPI read_seat(void *context)
{
	seat *const self = context;
	office *const owner = self->owner;
	BOOL stays = TRUE, left = FALSE;
	DWORD size;
	while (stays && move(self, FALSE, &size, sizeof size) && size >= 4 && size <= LARGEST_MESSAGE) {
		BYTE *const bytes = make_room(size);
		stays = bytes && move(self, FALSE, bytes, size);
		if (stays)
			left = !(stays = hear(self, bytes, size));
		give_back(bytes);
	}
	SetEvent(self->greeted);
	if (take_out(self)) {
		DPL_MESSAGE_DISCONNECT told = {sizeof told, self->handle, left ? DPN_OK : DPNERR_CONNECTIONLOST, self->context};
		call(owner, DPL_MSGID_DISCONNECT, &told);
		leave_seat(self);
	}
	leave_seat(self);
	return 0;
}

/* ---- seats ---- */

seat *new_seat(office *self, HANDLE pipe, void *context)
{
	seat *const made = make_room(sizeof *made);
	HANDLE thread;
	if (!made) {
		CloseHandle(pipe);
		return NULL;
	}
	/* The list, the thread and the caller. */
	made->references = 3;
	made->owner = self;
	made->pipe = pipe;
	made->context = context;
	made->ends = CreateEventW(NULL, TRUE, FALSE, NULL);
	made->reads = CreateEventW(NULL, TRUE, FALSE, NULL);
	made->writes = CreateEventW(NULL, TRUE, FALSE, NULL);
	made->greeted = CreateEventW(NULL, TRUE, FALSE, NULL);
	InitializeCriticalSection(&made->writing);
	InterlockedIncrement(&self->references);
	EnterCriticalSection(&self->lock);
	made->handle = ++self->last_handle;
	made->next = self->seats;
	self->seats = made;
	LeaveCriticalSection(&self->lock);
	if ((thread = CreateThread(NULL, 0, read_seat, made, 0, &made->reader)))
		CloseHandle(thread);
	else {
		take_out(made);
		leave_seat(made);
		leave_seat(made);
		leave_seat(made);
		return NULL;
	}
	return made;
}

void leave_seat(seat *self)
{
	office *const owner = self->owner;
	if (InterlockedDecrement(&self->references))
		return;
	CloseHandle(self->pipe);
	CloseHandle(self->ends);
	CloseHandle(self->reads);
	CloseHandle(self->writes);
	CloseHandle(self->greeted);
	DeleteCriticalSection(&self->writing);
	give_back(self->settings);
	give_back(self);
	if (!InterlockedDecrement(&owner->references))
		free_office(owner);
}

seat *seat_of(office *self, DPNHANDLE handle)
{
	seat *one;
	EnterCriticalSection(&self->lock);
	for (one = self->seats; one && one->handle != handle; one = one->next)
		;
	if (one)
		InterlockedIncrement(&one->references);
	LeaveCriticalSection(&self->lock);
	return one;
}

/* The seat after another one in the list, held, while the other one is let go. */
static seat *seat_after(office *self, seat *before)
{
	seat *one, *next = NULL;
	EnterCriticalSection(&self->lock);
	for (one = self->seats; one; one = one->next)
		if ((!before || one->handle < before->handle) && (!next || one->handle > next->handle))
			next = one;
	if (next)
		InterlockedIncrement(&next->references);
	LeaveCriticalSection(&self->lock);
	if (before)
		leave_seat(before);
	return next;
}
