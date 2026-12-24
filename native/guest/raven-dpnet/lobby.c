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

static ULONG WINAPI program_reference(IDirectPlay8LobbiedApplication *face) { return InterlockedIncrement(&of_program(face)->references); }
static ULONG WINAPI program_release(IDirectPlay8LobbiedApplication *face) { return release(of_program(face)); }

/* A program that a lobby started hears of it before this returns. */
static HRESULT WINAPI program_initialize(IDirectPlay8LobbiedApplication *face, void *user, PFNDPNMESSAGEHANDLER handler, DPNHANDLE *handle, DWORD flags)
{
	lobby *const self = of_program(face);
	const HRESULT status = initialize(self, user, handler);
	WCHAR name[MAX_PATH + 40];
	HANDLE pipe;
	seat *made;
	(void)flags;
	if (handle)
		*handle = 0;
	if (FAILED(status))
		return status;
	take_place(&self->place);
	pipe_of_process(GetCurrentProcessId(), name);
	pipe = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
	if (pipe == INVALID_HANDLE_VALUE || !(made = new_seat(&self->shared, pipe, NULL)))
		return DPN_OK;
	if (WaitForSingleObject(made->greeted, GREETING_PATIENCE) == WAIT_OBJECT_0 && handle)
		*handle = made->handle;
	leave_seat(made);
	return DPN_OK;
}

static HRESULT WINAPI program_register(IDirectPlay8LobbiedApplication *face, DPL_PROGRAM_DESC *about, DWORD flags)
{
	(void)flags;
	return of_program(face)->shared.handler ? register_program(about) : DPNERR_UNINITIALIZED;
}

static HRESULT WINAPI program_forget(IDirectPlay8LobbiedApplication *face, GUID *application, DWORD flags)
{
	(void)flags;
	if (!application)
		return DPNERR_INVALIDPOINTER;
	return of_program(face)->shared.handler ? forget_program(application) : DPNERR_UNINITIALIZED;
}

static HRESULT WINAPI program_send(IDirectPlay8LobbiedApplication *face, DPNHANDLE handle, BYTE *bytes, DWORD size, DWORD flags)
{
	(void)flags;
	return send_data(&of_program(face)->shared, handle, bytes, size);
}

static HRESULT WINAPI program_available(IDirectPlay8LobbiedApplication *face, WINBOOL available, DWORD flags)
{
	lobby *const self = of_program(face);
	if (!self->shared.handler)
		return DPNERR_UNINITIALIZED;
	if (available)
		return start_listening(self, (flags & DPLAVAILABLE_ALLOWMULTIPLECONNECT) != 0);
	stop_listening(self);
	return DPN_OK;
}

static HRESULT WINAPI program_status(IDirectPlay8LobbiedApplication *face, DPNHANDLE handle, DWORD state, DWORD flags)
{
	HRESULT status;
	letter made;
	(void)flags;
	if (!of_program(face)->shared.handler)
		return DPNERR_UNINITIALIZED;
	start_letter(&made, LOBBY_STATUS);
	put_number(&made, state);
	status = send_to_seats(&of_program(face)->shared, handle, &made);
	drop_letter(&made);
	return status;
}

static HRESULT WINAPI program_close(IDirectPlay8LobbiedApplication *face, DWORD flags) { return (void)flags, close_lobby(of_program(face)); }

static HRESULT WINAPI program_get_settings(IDirectPlay8LobbiedApplication *face, DPNHANDLE handle, DPL_CONNECTION_SETTINGS *out, DWORD *size, DWORD flags)
{
	(void)flags;
	return get_settings(&of_program(face)->shared, handle, out, size);
}

static HRESULT WINAPI program_set_settings(IDirectPlay8LobbiedApplication *face, DPNHANDLE handle, const DPL_CONNECTION_SETTINGS *settings, DWORD flags)
{
	(void)flags;
	return set_settings(&of_program(face)->shared, handle, settings);
}

static IDirectPlay8LobbiedApplicationVtbl program_table = {program_query, program_reference, program_release, program_initialize, program_register,
	program_forget, program_send, program_available, program_status, program_close, program_get_settings, program_set_settings};

/* ---- the lobby ---- */

static HRESULT WINAPI client_query(IDirectPlay8LobbyClient *face, REFIID iid, void **out)
{
	return query(of_client(face), &IID_IDirectPlay8LobbyClient, iid, out);
}

static ULONG WINAPI client_reference(IDirectPlay8LobbyClient *face) { return InterlockedIncrement(&of_client(face)->references); }
static ULONG WINAPI client_release(IDirectPlay8LobbyClient *face) { return release(of_client(face)); }

static HRESULT WINAPI client_initialize(IDirectPlay8LobbyClient *face, void *user, PFNDPNMESSAGEHANDLER handler, DWORD flags)
{
	(void)flags;
	return initialize(of_client(face), user, handler);
}

static HRESULT WINAPI client_list(IDirectPlay8LobbyClient *face, GUID *application, BYTE *out, DWORD *size, DWORD *count, DWORD flags)
{
	(void)flags;
	return of_client(face)->shared.handler ? list_programs(application, out, size, count) : DPNERR_UNINITIALIZED;
}

static HANDLE reach_waiting(const GUID *application)
{
	WCHAR name[MAX_PATH + 40];
	return find_waiting(application, name) ? CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL) :
		INVALID_HANDLE_VALUE;
}

static HRESULT launch(const GUID *application, DWORD patience, HANDLE *pipe)
{
	const DWORD began = GetTickCount();
	WCHAR name[MAX_PATH + 40];
	PROCESS_INFORMATION started;
	BOOL launcher;
	const HRESULT status = start_program(application, &started, &launcher);
	if (FAILED(status))
		return status;
	pipe_of_process(started.dwProcessId, name);
	*pipe = launcher ? INVALID_HANDLE_VALUE : new_pipe(name);
	ResumeThread(started.hThread);
	CloseHandle(started.hThread);
	if (*pipe != INVALID_HANDLE_VALUE && !joined(*pipe, started.hProcess, patience)) {
		CloseHandle(*pipe);
		*pipe = INVALID_HANDLE_VALUE;
	}
	/* A launcher starts the program itself, which then waits. */
	while (launcher && (*pipe = reach_waiting(application)) == INVALID_HANDLE_VALUE && GetTickCount() - began < patience)
		Sleep(50);
	CloseHandle(started.hProcess);
	return *pipe == INVALID_HANDLE_VALUE ? DPNERR_TIMEDOUT : DPN_OK;
}

static HRESULT WINAPI client_connect(IDirectPlay8LobbyClient *face, DPL_CONNECT_INFO *about, void *context, DPNHANDLE *handle, DWORD patience, DWORD flags)
{
	lobby *const self = of_client(face);
	HANDLE pipe = INVALID_HANDLE_VALUE;
	HRESULT status = DPNERR_DOESNOTEXIST;
	letter made;
	seat *one;
	(void)flags;
	if (!about || !handle)
		return DPNERR_INVALIDPOINTER;
	if (about->dwSize != sizeof *about || (about->dwLobbyConnectDataSize && !about->pvLobbyConnectData))
		return DPNERR_INVALIDPARAM;
	*handle = 0;
	if (!self->shared.handler)
		return DPNERR_UNINITIALIZED;
	if (!(about->dwFlags & DPLCONNECT_LAUNCHNEW))
		pipe = reach_waiting(&about->guidApplication);
	if (pipe == INVALID_HANDLE_VALUE && about->dwFlags & (DPLCONNECT_LAUNCHNEW | DPLCONNECT_LAUNCHNOTFOUND))
		status = launch(&about->guidApplication, patience ? patience : INFINITE, &pipe);
	if (pipe == INVALID_HANDLE_VALUE)
		return status;
	if (!(one = new_seat(&self->shared, pipe, context)))
		return DPNERR_OUTOFMEMORY;
	start_letter(&made, LOBBY_CONNECTS);
	put_settings(&made, about->pdplConnectionSettings, about->pvLobbyConnectData, about->dwLobbyConnectDataSize);
	if (SUCCEEDED(status = send_to_seat(one, &made))) {
		*handle = one->handle;
		EnterCriticalSection(&self->shared.lock);
		if (!one->settings && about->pdplConnectionSettings && (one->settings = copy_bytes(made.bytes, made.size)))
			one->settings_size = made.size;
		LeaveCriticalSection(&self->shared.lock);
	}
	drop_letter(&made);
	leave_seat(one);
	return status;
}

static HRESULT WINAPI client_send(IDirectPlay8LobbyClient *face, DPNHANDLE handle, BYTE *bytes, DWORD size, DWORD flags)
{
	(void)flags;
	return send_data(&of_client(face)->shared, handle, bytes, size);
}

static HRESULT WINAPI client_leave(IDirectPlay8LobbyClient *face, DPNHANDLE handle, DWORD flags)
{
	(void)flags;
	return of_client(face)->shared.handler ? close_seat(&of_client(face)->shared, handle) : DPNERR_UNINITIALIZED;
}

static HRESULT WINAPI client_close(IDirectPlay8LobbyClient *face, DWORD flags) { return (void)flags, close_lobby(of_client(face)); }

static HRESULT WINAPI client_get_settings(IDirectPlay8LobbyClient *face, DPNHANDLE handle, DPL_CONNECTION_SETTINGS *out, DWORD *size, DWORD flags)
{
	(void)flags;
	return get_settings(&of_client(face)->shared, handle, out, size);
}

static HRESULT WINAPI client_set_settings(IDirectPlay8LobbyClient *face, DPNHANDLE handle, const DPL_CONNECTION_SETTINGS *settings, DWORD flags)
{
	(void)flags;
	return set_settings(&of_client(face)->shared, handle, settings);
}

static IDirectPlay8LobbyClientVtbl lobby_table = {client_query, client_reference, client_release, client_initialize, client_list, client_connect,
	client_send, client_leave, client_close, client_get_settings, client_set_settings};

/* ---- making them ---- */

static HRESULT make(BOOL program, REFIID iid, void **out)
{
	lobby *const made = make_room(sizeof *made);
	HRESULT status;
	if (!made)
		return DPNERR_OUTOFMEMORY;
	if (program)
		made->face.program.lpVtbl = &program_table;
	else
		made->face.client.lpVtbl = &lobby_table;
	made->references = 1;
	open_office(&made->shared);
	status = query(made, program ? &IID_IDirectPlay8LobbiedApplication : &IID_IDirectPlay8LobbyClient, iid, out);
	release(made);
	return status;
}

HRESULT make_lobbied(REFIID iid, void **out) { return make(TRUE, iid, out); }
HRESULT make_lobby_client(REFIID iid, void **out) { return make(FALSE, iid, out); }
