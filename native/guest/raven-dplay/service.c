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

HRESULT change_group(session *self, DPID group, DPID id, BOOL groups, BOOL add)
{
	const envelope message = {.kind = groups ? add ? DPSYS_ADDGROUPTOGROUP : DPSYS_DELETEGROUPFROMGROUP : add ? DPSYS_ADDPLAYERTOGROUP :
		DPSYS_DELETEPLAYERFROMGROUP, .id = group, .other = id};
	const WORD command = groups ? add ? GROUP_IN_GROUP : GROUP_OUT_OF_GROUP : add ? PLAYER_IN_GROUP : PLAYER_OUT_OF_GROUP;
	member *into, *one;
	HRESULT status;
	id_list *list;
	letter what;
	EnterCriticalSection(&self->lock);
	if (SUCCEEDED(status = state_of(self))) {
		into = group_of(self, group);
		one = groups ? group_of(self, id) : player_of(self, id);
		if (!into)
			status = DPERR_INVALIDGROUP;
		else if (!one || (one->flags & IS_SYSTEM))
			status = groups ? DPERR_INVALIDGROUP : DPERR_INVALIDPLAYER;
		else if (add ? add_id(list = groups ? &into->shortcuts : &into->players, id) : remove_id(list = groups ? &into->shortcuts : &into->players, id)) {
			one->flags |= IN_GROUP;
			start_change(&what, command, id, group, self, NULL);
			send_to_all(self, &what);
			notify(self, &message, 0);
		} else if (!add)
			status = groups ? DPERR_INVALIDGROUP : DPERR_INVALIDPLAYER;
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

/* The player or group whose name or data a program may set, which is one of this machine unless the change stays here. */
static member *own_member(session *self, BOOL group, DPID id, BOOL here, HRESULT *status)
{
	member *one = NULL;
	if (FAILED(*status = state_of(self)))
		return NULL;
	one = group ? group_of(self, id) : player_of(self, id);
	if (!one || (one->flags & IS_SYSTEM))
		*status = group ? DPERR_INVALIDGROUP : DPERR_INVALIDPLAYER;
	else if (!here && !(one->flags & IS_LOCAL) && !self->hosting)
		*status = DPERR_ACCESSDENIED;
	return SUCCEEDED(*status) ? one : NULL;
}

HRESULT rename_member(session *self, BOOL group, DPID id, const WCHAR *brief, const WCHAR *formal, DWORD flags)
{
	const envelope message = {.kind = DPSYS_SETPLAYERORGROUPNAME, .type = group ? DPPLAYERTYPE_GROUP : DPPLAYERTYPE_PLAYER, .id = id,
		.names = {(WCHAR *)brief, (WCHAR *)formal}};
	const BOOL here = (flags & DPSET_LOCAL) != 0;
	HRESULT status;
	letter what;
	member *one;
	DWORD at;
	EnterCriticalSection(&self->lock);
	if ((one = own_member(self, group, id, here, &status)) && SUCCEEDED(status = set_names(one, brief, formal)) && !here) {
		start_letter(&what, group ? GROUP_RENAMED : PLAYER_RENAMED);
		put_number(&what, 0);
		put_number(&what, id);
		at = put_number(&what, 0);
		put_number(&what, 0);
		set_number(&what, at, put_text(&what, brief));
		set_number(&what, at + 4, put_text(&what, formal));
		send_to_all(self, &what);
		notify(self, &message, id);
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

HRESULT change_data(session *self, BOOL group, DPID id, const void *data, DWORD size, DWORD flags)
{
	const envelope message = {.kind = DPSYS_SETPLAYERORGROUPDATA, .type = group ? DPPLAYERTYPE_GROUP : DPPLAYERTYPE_PLAYER, .id = id,
		.data = {{(BYTE *)data, data ? size : 0}}};
	const BOOL here = (flags & DPSET_LOCAL) != 0;
	HRESULT status;
	letter what;
	member *one;
	EnterCriticalSection(&self->lock);
	if ((one = own_member(self, group, id, here, &status)) && SUCCEEDED(status = set_blob(one->data + here, data, data ? size : 0)) && !here &&
		!(self->about.dwFlags & DPSESSION_NODATAMESSAGES)) {
		start_letter(&what, group ? GROUP_DATA : PLAYER_DATA);
		put_number(&what, 0);
		put_number(&what, id);
		put_number(&what, data ? size : 0);
		put_number(&what, 24);
		put(&what, data, data ? size : 0);
		send_to_all(self, &what);
		notify(self, &message, id);
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

/* ---- messages ---- */

static HRESULT post_any(session *self, DPID from, DPID to, DWORD flags, const void *data, DWORD size, WORD command)
{
	const member *one;
	HRESULT status;
	EnterCriticalSection(&self->lock);
	if (SUCCEEDED(status = state_of(self))) {
		one = player_of(self, from);
		if (!one || !(one->flags & IS_LOCAL) || (one->flags & IS_SYSTEM))
			status = DPERR_INVALIDPLAYER;
		else if (to && (!(one = member_of(self, to)) || one->awaited || (one->flags & IS_SYSTEM)))
			status = DPERR_INVALIDPLAYER;
		else
			status = send_to_group(self, to, from, data, size, (flags & DPSEND_GUARANTEED) != 0, command);
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

HRESULT post_message(session *self, DPID from, DPID to, DWORD flags, const void *data, DWORD size)
{
	return data && size ? post_any(self, from, to, flags, data, size, 0) : DPERR_INVALIDPARAMS;
}

HRESULT post_chat(session *self, DPID from, DPID to, DWORD flags, const WCHAR *text)
{
	return post_any(self, from, to, flags, text, text ? (lstrlenW(text) + 1) * sizeof *text : 0, CHAT);
}

/* ---- the way of a lobby ---- */

HRESULT connect_session(session *self, const DPLCONNECTION *how, BOOL narrow, DWORD flags)
{
	enum { LOOKS = 5, LOOK_FOR = 1000 };
	found_session *list = NULL;
	const found_session *one = NULL;
	DPSESSIONDESC2 about;
	WCHAR *name, *password;
	HRESULT status;
	int look;
	(void)flags;
	if (!how || !how->lpSessionDesc)
		return DPERR_INVALIDPARAMS;
	about = *how->lpSessionDesc;
	name = widen(about.lpszSessionName, narrow);
	password = widen(about.lpszPassword, narrow);
	if (!same(&how->guidSP, &GUID_NULL) && !same(&how->guidSP, &DPSPGUID_TCPIP))
		status = DPERR_UNAVAILABLE;
	else
		status = how->lpAddress ? use_address(self, how->lpAddress) : (self->ready = TRUE, DP_OK);
	if (SUCCEEDED(status) && (how->dwFlags & DPLCONNECTION_CREATESESSION))
		status = open_session(self, &about, name, password, DPOPEN_CREATE);
	else if (SUCCEEDED(status)) {
		/* The host may still be starting. */
		for (look = 0; look < LOOKS && !one && SUCCEEDED(status); ++look) {
			free_found(list);
			status = find_sessions(self, &about.guidApplication, password, DPENUMSESSIONS_ALL | DPENUMSESSIONS_PASSWORDREQUIRED, LOOK_FOR, &list);
			for (one = list; one && !same(&about.guidInstance, &GUID_NULL) && !same(&one->about.guidInstance, &about.guidInstance); one = one->next)
				;
		}
		if (one)
			about.guidInstance = one->about.guidInstance;
		if (SUCCEEDED(status))
			status = one ? open_session(self, &about, NULL, password, DPOPEN_JOIN) : DPERR_NOSESSIONS;
		free_found(list);
	}
	give_back(name);
	give_back(password);
	return status;
}
