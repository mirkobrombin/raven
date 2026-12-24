/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: the two ends of a lobby: the client that looks for programs and starts them, and the program that is started or waits. */
#include "lobby.h"

/* How long a program that a lobby started waits for what the lobby has to say. */
enum { GREETING_PATIENCE = 10000 };

typedef struct {
	office shared;
	union {
		IDirectPlay8LobbyClient client;
		IDirectPlay8LobbiedApplication program;
	} face;
	LONG references;
	/* The program: where lobbies find it while it waits. */
	place place;
	HANDLE listener, stops;
	BOOL many;
} lobby;

static lobby *of_client(IDirectPlay8LobbyClient *face) { return CONTAINING_RECORD(face, lobby, face.client); }
static lobby *of_program(IDirectPlay8LobbiedApplication *face) { return CONTAINING_RECORD(face, lobby, face.program); }

static HRESULT query(lobby *self, const IID *own, REFIID iid, void **out)
{
	if (!out)
		return DPNERR_INVALIDPOINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, own) ? &self->face : NULL;
	if (!*out)
		return DPNERR_NOINTERFACE;
	InterlockedIncrement(&self->references);
	return DPN_OK;
}

static HRESULT initialize(lobby *self, void *user, PFNDPNMESSAGEHANDLER handler)
{
	HRESULT status = DPN_OK;
	if (!handler)
		return DPNERR_INVALIDPOINTER;
	EnterCriticalSection(&self->shared.lock);
	if (self->shared.handler)
		status = DPNERR_ALREADYINITIALIZED;
	else {
		self->shared.user = user;
		self->shared.handler = handler;
	}
	LeaveCriticalSection(&self->shared.lock);
	return status;
}

/* ---- waiting for lobbies ---- */

static HANDLE new_pipe(const WCHAR *name)
{
	return CreateNamedPipeW(name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, PIPE_UNLIMITED_INSTANCES,
		0x10000, 0x10000, 0, NULL);
}

/* Waits for the other end of the pipe. */
static BOOL joined(HANDLE pipe, HANDLE stops, DWORD patience)
{
	const HANDLE done = CreateEventW(NULL, TRUE, FALSE, NULL), both[] = {done, stops};
	OVERLAPPED way = {.hEvent = done};
	const BOOL now = ConnectNamedPipe(pipe, &way);
	const DWORD error = now ? ERROR_PIPE_CONNECTED : GetLastError();
	BOOL found = error == ERROR_PIPE_CONNECTED;
	DWORD nothing;
	if (error == ERROR_IO_PENDING) {
		if (WaitForMultipleObjects(stops ? 2 : 1, both, FALSE, patience) != WAIT_OBJECT_0)
			CancelIoEx(pipe, &way);
		found = GetOverlappedResult(pipe, &way, &nothing, TRUE);
	}
	CloseHandle(done);
	return found;
}

typedef struct {
	lobby *owner;
	HANDLE pipe, stops;
} watch;
