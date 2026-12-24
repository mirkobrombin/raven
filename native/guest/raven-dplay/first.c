/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dplayx component: the first IDirectPlay, which only knows ANSI texts and sessions with a number. */
#include "dplay_session.h"

typedef struct {
	IDirectPlay face;
	session *owner;
} first_door;

static session *owner_of(IDirectPlay *self) { return CONTAINING_RECORD(self, first_door, face)->owner; }
/* The later form, in ANSI, which does the work. */
static IDirectPlay4 *later(IDirectPlay *self) { return &owner_of(self)->doors[TRUE].face; }

static HRESULT WINAPI first_query(IDirectPlay *self, REFIID iid, void **out) { return query_session(owner_of(self), iid, out); }
static ULONG WINAPI first_reference(IDirectPlay *self) { return reference_session(owner_of(self)); }
static ULONG WINAPI first_release(IDirectPlay *self) { return release_session(owner_of(self)); }

static HRESULT WINAPI first_add(IDirectPlay *self, DPID group, DPID player) { return IDirectPlayX_AddPlayerToGroup(later(self), group, player); }
static HRESULT WINAPI first_remove(IDirectPlay *self, DPID group, DPID player) { return IDirectPlayX_DeletePlayerFromGroup(later(self), group, player); }
static HRESULT WINAPI first_end_player(IDirectPlay *self, DPID id) { return IDirectPlayX_DestroyPlayer(later(self), id); }
static HRESULT WINAPI first_end_group(IDirectPlay *self, DPID id) { return IDirectPlayX_DestroyGroup(later(self), id); }
static HRESULT WINAPI first_close(IDirectPlay *self) { return IDirectPlayX_Close(later(self)); }
static HRESULT WINAPI first_count(IDirectPlay *self, DPID id, LPDWORD count) { return IDirectPlayX_GetMessageCount(later(self), id, count); }

/* This version gives the event of a player out, and the program closes it. */
static HRESULT WINAPI first_new_player(IDirectPlay *self, LPDPID id, LPSTR brief, LPSTR formal, LPHANDLE rings)
{
	DPNAME name = {sizeof name};
	HANDLE event = rings ? CreateEventW(NULL, FALSE, FALSE, NULL) : NULL;
	HRESULT status;
	name.lpszShortNameA = brief;
	name.lpszLongNameA = formal;
	status = IDirectPlayX_CreatePlayer(later(self), id, &name, event, NULL, 0, 0);
	if (FAILED(status) && event) {
		CloseHandle(event);
		event = NULL;
	}
	if (rings)
		*rings = event;
	return status;
}

static HRESULT WINAPI first_new_group(IDirectPlay *self, LPDPID id, LPSTR brief, LPSTR formal)
{
	DPNAME name = {sizeof name};
	name.lpszShortNameA = brief;
	name.lpszLongNameA = formal;
	return IDirectPlayX_CreateGroup(later(self), id, &name, NULL, 0, 0);
}

static HRESULT WINAPI first_rename(IDirectPlay *self, DPID id, LPSTR brief, LPSTR formal)
{
	DPNAME name = {sizeof name};
	name.lpszShortNameA = brief;
	name.lpszLongNameA = formal;
	return IDirectPlayX_SetPlayerName(later(self), id, &name, DPSET_GUARANTEED);
}

static HRESULT give_name(const char *text, char *out, DWORD *size)
{
	const DWORD needed = lstrlenA(text ? text : "") + 1, room = size ? *size : 0;
	if (!size)
		return DP_OK;
	*size = needed;
	if (!out || room < needed)
		return DPERR_BUFFERTOOSMALL;
	memcpy(out, text ? text : "", needed);
	return DP_OK;
}

static HRESULT WINAPI first_name(IDirectPlay *self, DPID id, LPSTR brief, LPDWORD brief_size, LPSTR formal, LPDWORD formal_size)
{
	DWORD size = 0;
	DPNAME *name;
	HRESULT status = IDirectPlayX_GetPlayerName(later(self), id, NULL, &size), other;
	if (status != DPERR_BUFFERTOOSMALL)
		return status;
	if (!(name = make_room(size)))
		return DPERR_OUTOFMEMORY;
	if (SUCCEEDED(status = IDirectPlayX_GetPlayerName(later(self), id, name, &size))) {
		status = give_name(name->lpszShortNameA, brief, brief_size);
		other = give_name(name->lpszLongNameA, formal, formal_size);
		if (SUCCEEDED(status))
			status = other;
	}
	give_back(name);
	return status;
}
