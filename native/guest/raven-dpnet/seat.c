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
