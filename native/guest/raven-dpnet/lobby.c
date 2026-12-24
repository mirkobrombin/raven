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

static DWORD WINAPI wait_for_lobbies(void *context)
{
	const watch self = *(watch *)context;
	HANDLE pipe = self.pipe;
	give_back(context);
	while (pipe != INVALID_HANDLE_VALUE && joined(pipe, self.stops, INFINITE)) {
		HANDLE next = INVALID_HANDLE_VALUE;
		seat *made;
		if (self.owner->many)
			next = new_pipe(self.owner->place.pipe);
		else
			ResetEvent(self.owner->place.waits);
		if ((made = new_seat(&self.owner->shared, pipe, NULL)))
			leave_seat(made);
		pipe = next;
	}
	if (pipe != INVALID_HANDLE_VALUE)
		CloseHandle(pipe);
	return 0;
}

static void stop_listening(lobby *self)
{
	if (!self->listener)
		return;
	ResetEvent(self->place.waits);
	SetEvent(self->stops);
	WaitForSingleObject(self->listener, INFINITE);
	CloseHandle(self->listener);
	CloseHandle(self->stops);
	self->listener = self->stops = NULL;
}

static HRESULT start_listening(lobby *self, BOOL many)
{
	watch *const made = make_room(sizeof *made);
	HRESULT status = DPNERR_OUTOFMEMORY;
	stop_listening(self);
	if (!made || (!self->place.waits && FAILED(status = take_place(&self->place)))) {
		give_back(made);
		return status;
	}
	self->many = many;
	self->stops = CreateEventW(NULL, TRUE, FALSE, NULL);
	*made = (watch){self, new_pipe(self->place.pipe), self->stops};
	if (made->pipe != INVALID_HANDLE_VALUE && (self->listener = CreateThread(NULL, 0, wait_for_lobbies, made, CREATE_SUSPENDED, NULL))) {
		SetEvent(self->place.waits);
		ResumeThread(self->listener);
		return DPN_OK;
	}
	if (made->pipe != INVALID_HANDLE_VALUE)
		CloseHandle(made->pipe);
	CloseHandle(self->stops);
	self->stops = NULL;
	give_back(made);
	return DPNERR_GENERIC;
}

/* ---- the end ---- */

static HRESULT close_lobby(lobby *self)
{
	HRESULT status = DPN_OK;
	stop_listening(self);
	if (self->place.waits)
		CloseHandle(self->place.waits);
	self->place.waits = NULL;
	close_seat(&self->shared, DPLHANDLE_ALLCONNECTIONS);
	EnterCriticalSection(&self->shared.lock);
	if (!self->shared.handler)
		status = DPNERR_UNINITIALIZED;
	self->shared.handler = NULL;
	LeaveCriticalSection(&self->shared.lock);
	/* A call that another thread is in ends first. */
	EnterCriticalSection(&self->shared.calls);
	LeaveCriticalSection(&self->shared.calls);
	return status;
}

static ULONG release(lobby *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	close_lobby(self);
	if (!InterlockedDecrement(&self->shared.references))
		free_office(&self->shared);
	return 0;
}

/* ---- the program ---- */

static HRESULT WINAPI program_query(IDirectPlay8LobbiedApplication *face, REFIID iid, void **out)
{
	return query(of_program(face), &IID_IDirectPlay8LobbiedApplication, iid, out);
}
