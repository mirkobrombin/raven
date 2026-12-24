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
