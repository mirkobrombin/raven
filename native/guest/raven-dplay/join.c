/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dplayx component: finding, opening and leaving sessions. */
#include "dplay_session.h"

/* How long the host has for an answer; one that takes a machine in first waits for the others. */
enum { ANSWER_WITHIN = 5000, JOIN_WITHIN = 20000, LOOK_AGAIN = 1000 };

HRESULT ask_host(session *self, letter *what, const SOCKADDR_IN *host, DWORD answer, DWORD timeout)
{
	HRESULT status;
	EnterCriticalSection(&self->questions);
	EnterCriticalSection(&self->lock);
	ResetEvent(self->answered);
	self->asked = *host;
	self->result = DPERR_TIMEOUT;
	self->expects = answer;
	status = send_letter(self, what, host, TRUE);
	LeaveCriticalSection(&self->lock);
	wake_wire(self);
	if (SUCCEEDED(status))
		WaitForSingleObject(self->answered, timeout);
	EnterCriticalSection(&self->lock);
	self->expects = 0;
	if (SUCCEEDED(status))
		status = self->result;
	LeaveCriticalSection(&self->lock);
	LeaveCriticalSection(&self->questions);
	return status;
}

static HRESULT ask_id(session *self, BOOL group, DWORD flags, const SOCKADDR_IN *host, DWORD *out)
{
	HRESULT status;
	letter what;
	start_letter(&what, group ? WANTS_GROUP : WANTS_PLAYER);
	put_number(&what, flags);
	status = ask_host(self, &what, host, ID_REPLY, ANSWER_WITHIN);
	*out = self->answer;
	return status;
}

HRESULT get_id(session *self, BOOL group, DWORD *out)
{
	const DWORD began = GetTickCount();
	const member *host;
	SOCKADDR_IN place;
	HRESULT status = DP_OK;
	member *awaited;
	DWORD asked;
	BOOL again;
	EnterCriticalSection(&self->lock);
	/* While the last host is gone and the next one has not said so yet, there is nobody to ask. */
	while (!self->hosting && !member_of(self, self->host) && self->open && !self->lost && GetTickCount() - began < ANSWER_WITHIN)
		SleepConditionVariableCS(&self->host_known, &self->lock, ANSWER_WITHIN);
	if (self->hosting) {
		if (!group && ((self->about.dwMaxPlayers && count_players(self) >= self->about.dwMaxPlayers) ||
			(self->about.dwFlags & DPSESSION_NEWPLAYERSDISABLED)))
			status = DPERR_CANTCREATEPLAYER;
		else if (!(*out = fresh_id(self)) || !(awaited = add_member(self, *out, group)))
			status = DPERR_OUTOFMEMORY;
		else
			awaited->awaited = TRUE;
		LeaveCriticalSection(&self->lock);
		return status;
	}
	if ((host = member_of(self, asked = self->host)))
		place = host->places[0];
	LeaveCriticalSection(&self->lock);
	if (!host)
		return DPERR_NOCONNECTION;
	status = ask_id(self, group, IS_LOCAL, &place, out);
	if (status == DPERR_NOCONNECTION || status == DPERR_TIMEOUT) {
		/* The one that was asked may have been on its way out. */
		EnterCriticalSection(&self->lock);
		again = self->open && !self->lost && self->host != asked && GetTickCount() - began < ANSWER_WITHIN;
		LeaveCriticalSection(&self->lock);
		if (again)
			return get_id(self, group, out);
	}
	return status == DPERR_NONEWPLAYERS ? DPERR_CANTCREATEPLAYER : status;
}

/* ---- sessions ---- */

void free_found(found_session *list)
{
	while (list) {
		found_session *const next = list->next;
		give_back(list->name);
		give_back(list);
		list = next;
	}
}

static found_session *copy_found(const found_session *list)
{
	found_session *made = NULL, *one;
	/* The newest is first in the list, and comes last in the copy. */
	for (; list; list = list->next)
		if ((one = make_room(sizeof *one))) {
			*one = *list;
			one->name = copy_text(list->name);
			one->next = made;
			made = one;
		}
	return made;
}

HRESULT find_sessions(session *self, const GUID *application, const WCHAR *password, DWORD flags, DWORD timeout, found_session **out)
{
	const DWORD start = GetTickCount();
	HRESULT status = start_wire(self);
	DWORD gone;
	*out = NULL;
	if (FAILED(status))
		return status;
	EnterCriticalSection(&self->lock);
	if (!self->looking) {
		free_found(self->found);
		self->found = NULL;
	}
	self->looked_for = *application;
	give_back(self->look_password);
	self->look_password = copy_text(password);
	self->look_flags = flags & (DPENUMSESSIONS_AVAILABLE | DPENUMSESSIONS_ALL | DPENUMSESSIONS_PASSWORDREQUIRED);
	LeaveCriticalSection(&self->lock);
	/* A datagram may get lost, so the question goes out again while there is time. */
	while ((gone = GetTickCount() - start) < timeout) {
		EnterCriticalSection(&self->lock);
		look_for_sessions(self);
		LeaveCriticalSection(&self->lock);
		Sleep(min(timeout - gone, LOOK_AGAIN));
	}
	EnterCriticalSection(&self->lock);
	*out = copy_found(self->found);
	LeaveCriticalSection(&self->lock);
	return DP_OK;
}

static member *add_own_machine(session *self, DWORD id, DWORD flags)
{
	member *const made = add_member(self, id, FALSE);
	if (!made)
		return NULL;
	made->flags = IS_SYSTEM | IN_GROUP | IS_LOCAL | flags;
	made->machine = self->own = id;
	own_places(self, made->places);
	return made;
}

static HRESULT host_session(session *self, DPSESSIONDESC2 *about, const WCHAR *name, const WCHAR *password)
{
	HRESULT status;
	GUID chance;
	DWORD id;
	EnterCriticalSection(&self->lock);
	if (FAILED(status = listen_as_host(self)) || FAILED(status = CoCreateGuid(&about->guidInstance)) || FAILED(status = CoCreateGuid(&chance))) {
		LeaveCriticalSection(&self->lock);
		return status;
	}
	self->about = *about;
	self->about.dwSize = sizeof self->about;
	self->about.lpszSessionName = self->about.lpszPassword = NULL;
	self->about.dwCurrentPlayers = 0;
	/* What the IDs of this session are mixed with, so that they are not those of another one. */
	self->about.dwReserved1 = chance.Data1;
	if (password && *password)
		self->about.dwFlags |= DPSESSION_PASSWORDREQUIRED;
	self->unique = chance.Data2;
	self->name = copy_text(name);
	self->password = copy_text(password && *password ? password : NULL);
	id = fresh_id(self);
	self->open = self->hosting = TRUE;
	self->host = id;
	if (!add_own_machine(self, id, IS_HOST))
		status = DPERR_OUTOFMEMORY;
	LeaveCriticalSection(&self->lock);
	wake_wire(self);
	return status;
}

static HRESULT join_session(session *self, const GUID *instance, const WCHAR *password)
{
	const found_session *one;
	SOCKADDR_IN host = {0};
	HRESULT status;
	member *own;
	letter what;
	DWORD id, at;
	EnterCriticalSection(&self->lock);
	for (one = self->found; one && !same(&one->about.guidInstance, instance); one = one->next)
		;
	if (one) {
		host = one->host;
		self->about = one->about;
	}
	LeaveCriticalSection(&self->lock);
	if (!one)
		return DPERR_NOSESSIONS;
	if (FAILED(status = ask_id(self, FALSE, IS_SYSTEM | IS_LOCAL, &host, &id)))
		return status == DPERR_TIMEOUT ? DPERR_NOCONNECTION : status;
	EnterCriticalSection(&self->lock);
	self->open = TRUE;
	self->password = copy_text(password && *password ? password : NULL);
	if (!(own = add_own_machine(self, id, 0))) {
		LeaveCriticalSection(&self->lock);
		return DPERR_OUTOFMEMORY;
	}
	start_letter(&what, JOIN);
	put_number(&what, 0);
	put_number(&what, id);
	put_number(&what, 0);
	put_number(&what, 28);
	at = put_number(&what, 0);
	put_member(&what, self, own);
	set_number(&what, at, put_text(&what, password ? password : L""));
	put_number(&what, GetTickCount());
	LeaveCriticalSection(&self->lock);
	status = ask_host(self, &what, &host, ROSTER, JOIN_WITHIN);
	return status == DPERR_TIMEOUT ? DPERR_NOCONNECTION : status;
}

/* What a session leaves behind; the network goes on, for the next one. */
static void forget_session(session *self)
{
	clear_inbox(self, 0);
	clear_members(self);
	clear_parcels(self);
	end_as_host(self);
	give_back(self->name);
	give_back(self->password);
	self->name = self->password = NULL;
	self->open = self->hosting = self->lost = FALSE;
	self->own = self->host = 0;
	memset(&self->about, 0, sizeof self->about);
}

HRESULT open_session(session *self, DPSESSIONDESC2 *about, const WCHAR *name, const WCHAR *password, DWORD flags)
{
	HRESULT status;
	if (self->open)
		return DPERR_ALREADYINITIALIZED;
	if (FAILED(status = start_wire(self)))
		return status;
	status = flags & DPOPEN_CREATE ? host_session(self, about, name, password) : join_session(self, &about->guidInstance, password);
	if (FAILED(status)) {
		EnterCriticalSection(&self->lock);
		forget_session(self);
		LeaveCriticalSection(&self->lock);
	}
	return status;
}

HRESULT close_session(session *self)
{
	letter what;
	const member *one;
	EnterCriticalSection(&self->lock);
	if (!self->open) {
		LeaveCriticalSection(&self->lock);
		return DPERR_NOSESSIONS;
	}
	/* The players and groups of this machine leave first, and the machine last. */
	if (!self->lost)
		for (one = self->members; one; one = one->next)
			if (one->machine == self->own && !(one->flags & IS_SYSTEM) && !one->awaited) {
				start_letter(&what, one->group ? GROUP_GONE : PLAYER_GONE);
				put_number(&what, 0);
				put_number(&what, one->group ? 0 : one->id);
				put_number(&what, one->group ? one->id : 0);
				put_number(&what, 0);
				put_number(&what, 0);
				send_to_all(self, &what);
			}
	if (!self->lost && self->own) {
		start_letter(&what, PLAYER_GONE);
		put_number(&what, 0);
		put_number(&what, self->own);
		put_number(&what, 0);
		put_number(&what, 0);
		put_number(&what, 0);
		send_to_all(self, &what);
	}
	self->open = FALSE;
	self->looking = FALSE;
	LeaveCriticalSection(&self->lock);
	stop_wire(self);
	EnterCriticalSection(&self->lock);
	forget_session(self);
	free_found(self->found);
	self->found = NULL;
	LeaveCriticalSection(&self->lock);
	return DP_OK;
}
