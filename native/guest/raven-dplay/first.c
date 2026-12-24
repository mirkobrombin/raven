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

static HRESULT WINAPI first_enable(IDirectPlay *self, BOOL enable)
{
	session *const owner = owner_of(self);
	HRESULT status = DP_OK;
	EnterCriticalSection(&owner->lock);
	if (!owner->open)
		status = DPERR_NOSESSIONS;
	else if (enable)
		owner->about.dwFlags &= ~DPSESSION_NEWPLAYERSDISABLED;
	else
		owner->about.dwFlags |= DPSESSION_NEWPLAYERSDISABLED;
	LeaveCriticalSection(&owner->lock);
	return status;
}

/* ---- lists ---- */

typedef struct {
	LPDPENUMPLAYERSCALLBACK each;
	void *context;
} listener;

static BOOL CALLBACK list_one(DPID id, DWORD type, LPCDPNAME name, DWORD flags, LPVOID context)
{
	const listener *const self = context;
	(void)type;
	return self->each(id, name->lpszShortNameA, name->lpszLongNameA, flags, self->context);
}

static HRESULT WINAPI first_players(IDirectPlay *self, DWORD session, LPDPENUMPLAYERSCALLBACK each, LPVOID context, DWORD flags)
{
	listener to = {each, context};
	(void)session;
	return each ? IDirectPlayX_EnumPlayers(later(self), NULL, list_one, &to, flags & ~DPENUMPLAYERS_SESSION) : DPERR_INVALIDPARAMS;
}

static HRESULT WINAPI first_groups(IDirectPlay *self, DWORD session, LPDPENUMPLAYERSCALLBACK each, LPVOID context, DWORD flags)
{
	listener to = {each, context};
	(void)session;
	return each ? IDirectPlayX_EnumGroups(later(self), NULL, list_one, &to, flags & ~DPENUMPLAYERS_SESSION) : DPERR_INVALIDPARAMS;
}

static HRESULT WINAPI first_group_players(IDirectPlay *self, DPID group, LPDPENUMPLAYERSCALLBACK each, LPVOID context, DWORD flags)
{
	listener to = {each, context};
	return each ? IDirectPlayX_EnumGroupPlayers(later(self), group, NULL, list_one, &to, flags & ~DPENUMPLAYERS_SESSION) : DPERR_INVALIDPARAMS;
}

/* ---- sessions ---- */

typedef struct {
	LPDPENUMSESSIONSCALLBACK each;
	void *context;
} session_listener;

/* A session has a number here, which is the start of its identity; the application is named by its whole one. */
static BOOL CALLBACK session_one(LPCDPSESSIONDESC2 about, LPDWORD timeout, DWORD flags, LPVOID context)
{
	const session_listener *const self = context;
	DPSESSIONDESC made = {sizeof made};
	if (!about)
		return self->each(NULL, self->context, timeout, flags);
	made.guidSession = about->guidApplication;
	made.dwSession = about->guidInstance.Data1;
	made.dwMaxPlayers = about->dwMaxPlayers;
	made.dwCurrentPlayers = about->dwCurrentPlayers;
	made.dwFlags = about->dwFlags;
	if (about->lpszSessionNameA)
		lstrcpynA(made.szSessionName, about->lpszSessionNameA, sizeof made.szSessionName);
	made.dwUser1 = about->dwUser1;
	made.dwUser2 = about->dwUser2;
	made.dwUser3 = about->dwUser3;
	made.dwUser4 = about->dwUser4;
	return self->each(&made, self->context, timeout, flags);
}

static DPSESSIONDESC2 widen_about(DPSESSIONDESC *about)
{
	DPSESSIONDESC2 made = {sizeof made};
	made.dwFlags = about->dwFlags & (DPSESSION_NEWPLAYERSDISABLED | DPSESSION_MIGRATEHOST | DPSESSION_NOMESSAGEID | DPSESSION_JOINDISABLED);
	made.guidApplication = about->guidSession;
	made.dwMaxPlayers = about->dwMaxPlayers;
	made.lpszSessionNameA = about->szSessionName;
	made.lpszPasswordA = *about->szPassword ? about->szPassword : NULL;
	made.dwUser1 = about->dwUser1;
	made.dwUser2 = about->dwUser2;
	made.dwUser3 = about->dwUser3;
	made.dwUser4 = about->dwUser4;
	return made;
}

static HRESULT WINAPI first_sessions(IDirectPlay *self, LPDPSESSIONDESC wanted, DWORD timeout, LPDPENUMSESSIONSCALLBACK each, LPVOID context, DWORD flags)
{
	session_listener to = {each, context};
	DPSESSIONDESC2 about;
	if (!wanted || !each || wanted->dwSize != sizeof *wanted)
		return DPERR_INVALIDPARAMS;
	about = widen_about(wanted);
	return IDirectPlayX_EnumSessions(later(self), &about, timeout, session_one, &to, flags & (DPENUMSESSIONS_AVAILABLE | DPENUMSESSIONS_ALL));
}

static HRESULT WINAPI first_open(IDirectPlay *self, LPDPSESSIONDESC about)
{
	session *const owner = owner_of(self);
	const found_session *one;
	DPSESSIONDESC2 made;
	HRESULT status;
	DWORD way;
	if (!about || about->dwSize != sizeof *about)
		return DPERR_INVALIDPARAMS;
	made = widen_about(about);
	way = about->dwFlags & DPOPEN_CREATE ? DPOPEN_CREATE : DPOPEN_JOIN;
	/* The flags that say how to open share their bits with those of the session. */
	if (way == DPOPEN_CREATE || (about->dwFlags & DPOPEN_JOIN))
		made.dwFlags &= ~DPSESSION_NEWPLAYERSDISABLED;
	if (way == DPOPEN_JOIN) {
		EnterCriticalSection(&owner->lock);
		for (one = owner->found; one && one->about.guidInstance.Data1 != about->dwSession; one = one->next)
			;
		if (one)
			made.guidInstance = one->about.guidInstance;
		LeaveCriticalSection(&owner->lock);
		if (!one)
			return DPERR_NOSESSIONS;
	}
	status = IDirectPlayX_Open(later(self), &made, way);
	if (SUCCEEDED(status))
		about->dwSession = owner->about.guidInstance.Data1;
	return status;
}

/* ---- the rest ---- */

static HRESULT WINAPI first_caps(IDirectPlay *self, LPDPCAPS caps) { return IDirectPlayX_GetCaps(later(self), caps, 0); }
static HRESULT WINAPI first_player_caps(IDirectPlay *self, DPID id, LPDPCAPS caps) { return IDirectPlayX_GetPlayerCaps(later(self), id, caps, 0); }
static HRESULT WINAPI first_initialize(IDirectPlay *self, LPGUID provider) { return choose_provider(owner_of(self), provider); }
static HRESULT WINAPI first_save(IDirectPlay *self, LPSTR name) { return (void)self, (void)name, DPERR_UNSUPPORTED; }

static HRESULT WINAPI first_receive(IDirectPlay *self, LPDPID from, LPDPID to, DWORD flags, LPVOID data, LPDWORD size)
{
	session *const owner = owner_of(self);
	HRESULT status;
	if (!owner->ready)
		return DPERR_UNINITIALIZED;
	if (!from || !to || !size)
		return DPERR_INVALIDPARAMS;
	EnterCriticalSection(&owner->lock);
	status = owner->open ? take_message(owner, TRUE, TRUE, from, to, flags, data, size) : DPERR_NOSESSIONS;
	LeaveCriticalSection(&owner->lock);
	return status;
}

static HRESULT WINAPI first_send(IDirectPlay *self, DPID from, DPID to, DWORD flags, LPVOID data, DWORD size)
{
	return IDirectPlayX_Send(later(self), from, to, flags, data, size);
}

static IDirectPlayVtbl first_table = {
	.QueryInterface = first_query, .AddRef = first_reference, .Release = first_release, .AddPlayerToGroup = first_add, .Close = first_close,
	.CreatePlayer = first_new_player, .CreateGroup = first_new_group, .DeletePlayerFromGroup = first_remove, .DestroyPlayer = first_end_player,
	.DestroyGroup = first_end_group, .EnableNewPlayers = first_enable, .EnumGroupPlayers = first_group_players, .EnumGroups = first_groups,
	.EnumPlayers = first_players, .EnumSessions = first_sessions, .GetCaps = first_caps, .GetMessageCount = first_count,
	.GetPlayerCaps = first_player_caps, .GetPlayerName = first_name, .Initialize = first_initialize, .Open = first_open, .Receive = first_receive,
	.SaveSession = first_save, .Send = first_send, .SetPlayerName = first_rename};

void fill_first_table(session *self)
{
	self->first.face.lpVtbl = &first_table;
	self->first.owner = self;
}
