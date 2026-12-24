/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dplayx component: what programs do with players, groups and messages, for all versions of the interface. */
#include "dplay_session.h"

DWORD shown_flags(const member *one)
{
	return one->shown | (one->flags & IS_LOCAL ? DPENUMPLAYERS_LOCAL : 0);
}

/* A letter about a player or a group whose body is the common one: to whom, the player, the group, and what follows. */
static void start_change(letter *self, WORD command, DWORD player, DWORD group, const session *owner, const member *one)
{
	start_letter(self, command);
	put_number(self, 0);
	put_number(self, player);
	put_number(self, group);
	put_number(self, one ? 28 : 0);
	put_number(self, 0);
	if (one)
		put_member(self, owner, one);
	if (one && !one->group)
		put(self, "\0\0\0\0\0", 6);
}

static HRESULT state_of(const session *self) { return !self->open ? DPERR_NOSESSIONS : self->lost ? DPERR_SESSIONLOST : DP_OK; }

HRESULT create_member(session *self, BOOL group, DWORD parent, DPID *id, const WCHAR *brief, const WCHAR *formal, HANDLE rings, const void *data,
	DWORD size, DWORD flags)
{
	const DWORD known = group ? DPGROUP_STAGINGAREA | DPGROUP_HIDDEN : DPPLAYER_SERVERPLAYER | DPPLAYER_SPECTATOR;
	const BOOL server = !group && (flags & DPPLAYER_SERVERPLAYER);
	HRESULT status;
	member *made;
	letter what;
	DWORD given = DPID_SERVERPLAYER;
	EnterCriticalSection(&self->lock);
	status = state_of(self);
	if (SUCCEEDED(status) && server && (!self->hosting || member_of(self, given)))
		status = DPERR_CANTCREATEPLAYER;
	if (SUCCEEDED(status) && group && parent && !group_of(self, parent))
		status = DPERR_INVALIDGROUP;
	LeaveCriticalSection(&self->lock);
	if (FAILED(status) || (!server && FAILED(status = get_id(self, group, &given))))
		return status;
	EnterCriticalSection(&self->lock);
	made = member_of(self, given);
	if (FAILED(status = state_of(self)) || (!made && !(made = add_member(self, given, group)))) {
		LeaveCriticalSection(&self->lock);
		return FAILED(status) ? status : DPERR_OUTOFMEMORY;
	}
	made->awaited = FALSE;
	made->flags = IS_LOCAL;
	made->shown = flags & known;
	made->machine = self->own;
	made->owner = group ? self->own : 0;
	made->parent = parent;
	made->rings = rings;
	own_places(self, made->places);
	if (FAILED(status = set_names(made, brief, formal)) || FAILED(status = set_blob(made->data, data, size))) {
		drop_member(self, given);
		LeaveCriticalSection(&self->lock);
		return status;
	}
	*id = given;
	start_change(&what, group ? NEW_GROUP : NEW_PLAYER, given, 0, self, made);
	send_to_all(self, &what);
	tell_created(self, made);
	LeaveCriticalSection(&self->lock);
	return DP_OK;
}

HRESULT destroy_member(session *self, BOOL group, DPID id)
{
	const member *one;
	HRESULT status;
	letter what;
	EnterCriticalSection(&self->lock);
	if (SUCCEEDED(status = state_of(self))) {
		one = group ? group_of(self, id) : player_of(self, id);
		if (!one || (one->flags & IS_SYSTEM))
			status = group ? DPERR_INVALIDGROUP : DPERR_INVALIDPLAYER;
		else if (!(one->flags & IS_LOCAL) && !self->hosting)
			status = DPERR_ACCESSDENIED;
		else {
			start_change(&what, group ? GROUP_GONE : PLAYER_GONE, group ? 0 : id, group ? id : 0, self, NULL);
			send_to_all(self, &what);
			drop_member(self, id);
		}
	}
	LeaveCriticalSection(&self->lock);
	return status;
}
