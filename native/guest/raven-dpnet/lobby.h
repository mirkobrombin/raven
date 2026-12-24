/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: how a lobby finds, starts and reaches the programs that DirectPlay 8 sessions are played with. */
#pragma once

#include "session.h"

/* ---- programs.c ---- */

HRESULT register_program(const DPL_PROGRAM_DESC *about);
HRESULT forget_program(const GUID *application);
HRESULT list_programs(const GUID *application, void *out, DWORD *size, DWORD *count);
/* Starts the program, suspended when the lobby is to reach the very process. */
HRESULT start_program(const GUID *application, PROCESS_INFORMATION *out, BOOL *launcher);

/* A program that runs has the first free place under the name of its file, and an event that is set while it waits for a lobby. */
typedef struct {
	WCHAR pipe[MAX_PATH + 40];
	HANDLE waits;
} place;

HRESULT take_place(place *out);
/* The pipe of a program that waits. */
BOOL find_waiting(const GUID *application, WCHAR pipe[MAX_PATH + 40]);
void pipe_of_process(DWORD process, WCHAR pipe[MAX_PATH + 40]);

/* ---- settings.c ---- */

/* The messages between a lobby and a program. */
enum { LOBBY_CONNECTS = 1, LOBBY_SETTINGS, LOBBY_DATA, LOBBY_STATUS, LOBBY_LEAVES };

void put_settings(letter *what, const DPL_CONNECTION_SETTINGS *settings, const void *data, DWORD size);
/* Writes the settings into a program's buffer. It gets references to the addresses. */
HRESULT show_settings(const view *from, DPL_CONNECTION_SETTINGS *out, DWORD *size);
void drop_addresses(DPL_CONNECTION_SETTINGS *self);
/* What the lobby gave along with the settings. */
void data_beside(const view *from, const BYTE **data, DWORD *size);

/* ---- seat.c ---- */

typedef struct office office;

/* One end of a connection between a lobby and a program, with a thread that reads from it. */
typedef struct seat {
	struct seat *next;
	office *owner;
	LONG references;
	DPNHANDLE handle;
	HANDLE pipe, ends, reads, writes, greeted;
	CRITICAL_SECTION writing;
	void *context;
	/* The last settings that either end gave, as they travel. */
	BYTE *settings;
	DWORD settings_size, reader;
} seat;

/* What lobbies and programs have in common. */
struct office {
	CRITICAL_SECTION lock, calls;
	LONG references;
	void *user;
	PFNDPNMESSAGEHANDLER handler;
	seat *seats;
	DPNHANDLE last_handle;
};

void open_office(office *self);
void free_office(office *self);
/* Takes over the pipe, and reads from it at once. */
seat *new_seat(office *self, HANDLE pipe, void *context);
void leave_seat(seat *self);
/* A seat of the office, held, or NULL. */
seat *seat_of(office *self, DPNHANDLE handle);
HRESULT send_to_seat(seat *self, const letter *what);
/* Sends to one connection, or to all of them. */
HRESULT send_to_seats(office *self, DPNHANDLE handle, const letter *what);
HRESULT set_settings(office *self, DPNHANDLE handle, const DPL_CONNECTION_SETTINGS *settings);
HRESULT get_settings(office *self, DPNHANDLE handle, DPL_CONNECTION_SETTINGS *out, DWORD *size);
HRESULT send_data(office *self, DPNHANDLE handle, const void *bytes, DWORD size);
/* Ends one connection or all. */
HRESULT close_seat(office *self, DPNHANDLE handle);
