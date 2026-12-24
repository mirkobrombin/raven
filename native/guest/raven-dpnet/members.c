/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: what a program asks and changes about the players and groups of its session. */
#include "session.h"

static HRESULT leave(session *self, HRESULT status)
{
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT not_there(const session *self, HRESULT otherwise)
{
	return !self->handler ? DPNERR_UNINITIALIZED : self->state == JOINS ? DPNERR_CONNECTING : !self->own ? DPNERR_NOCONNECTION : otherwise;
}

/* ---- changes ---- */

/* Under the lock: the operation of a change, whose handle the program gets before anything can end it. */
static operation *begin_change(session *self, void *context, DPNHANDLE *handle, DWORD flags)
{
	const BOOL waits = (flags & DPNOP_SYNC) != 0;
	operation *const made = new_operation(self, DOES_CHANGE, context, waits);
	if (made && handle)
		*handle = waits ? 0 : made->handle;
	return made;
}

static HRESULT finish_change(session *self, operation *what, DWORD flags)
{
	SetEvent(self->wakes);
	return leave_operation(self, flags & DPNOP_SYNC ? what : NULL);
}

static void ask_change(session *self, const operation *what, DPNID id, DWORD which, const WCHAR *name, const void *data, DWORD size)
{
	DWORD holes[2];
	letter made;
	start_letter(&made, ASKS_CHANGE);
	put_number(&made, what->handle);
	put_number(&made, id);
	put_number(&made, which);
	holes[0] = put_hole(&made);
	holes[1] = put_hole(&made);
	if (which & DPNINFO_NAME)
		fill_hole(&made, holes[0], name, text_size(name));
	if (which & DPNINFO_DATA)
		fill_hole(&made, holes[1], data, size);
	say(self, self->host->line, &made);
	drop_letter(&made);
}

/* Before there is a session, the name and the data are kept for the one to come. */
static HRESULT keep_info(session *self, const DPN_PLAYER_INFO *info)
{
	entry kept = {.name = self->name, .data = self->data, .data_size = self->data_size};
	const HRESULT status = set_entry(&kept, info->dwInfoFlags, info->pwszName, info->pvData, info->dwDataSize);
	self->name = kept.name;
	self->data = kept.data;
	self->data_size = kept.data_size;
	return status;
}

static HRESULT change(session *self, DPNID id, DWORD which, const WCHAR *name, const void *data, DWORD size, void *context, DPNHANDLE *handle, DWORD flags)
{
	operation *const what = begin_change(self, context, handle, flags);
	if (!what)
		return leave(self, DPNERR_OUTOFMEMORY);
	if (is_hosting(self))
		change_info(self, id, which, name, data, size, self->own->id, what->handle);
	else
		ask_change(self, what, id, which, name, data, size);
	return finish_change(self, what, flags);
}

HRESULT session_set_info(session *self, const DPN_PLAYER_INFO *info, void *context, DPNHANDLE *handle, DWORD flags)
{
	if (!info || (info->dwInfoFlags & DPNINFO_DATA && info->dwDataSize && !info->pvData))
		return DPNERR_INVALIDPOINTER;
	if (info->dwSize != sizeof *info)
		return DPNERR_INVALIDPARAM;
	EnterCriticalSection(&self->lock);
	if (!self->handler)
		return leave(self, DPNERR_UNINITIALIZED);
	if (self->state == JOINS)
		return leave(self, DPNERR_CONNECTING);
	if (!self->own || !self->host)
		return leave(self, keep_info(self, info));
	return change(self, self->own->id, info->dwInfoFlags, info->pwszName, info->pvData, info->dwDataSize, context, handle, flags);
}

HRESULT session_set_group(session *self, DPNID id, const DPN_GROUP_INFO *info, void *context, DPNHANDLE *handle, DWORD flags)
{
	if (!info || (info->dwInfoFlags & DPNINFO_DATA && info->dwDataSize && !info->pvData))
		return DPNERR_INVALIDPOINTER;
	if (info->dwSize != sizeof *info)
		return DPNERR_INVALIDPARAM;
	EnterCriticalSection(&self->lock);
	if (!self->own || !self->host || !group_of(self, id))
		return leave(self, not_there(self, DPNERR_INVALIDGROUP));
	return change(self, id, info->dwInfoFlags, info->pwszName, info->pvData, info->dwDataSize, context, handle, flags);
}

HRESULT session_new_group(session *self, const DPN_GROUP_INFO *info, void *group_context, void *context, DPNHANDLE *handle, DWORD flags)
{
	const WCHAR *const name = info && info->dwInfoFlags & DPNINFO_NAME ? info->pwszName : NULL;
	const DWORD size = info && info->dwInfoFlags & DPNINFO_DATA ? info->dwDataSize : 0;
	operation *what;
	DWORD holes[2];
	letter made;
	if (!info || (size && !info->pvData))
		return DPNERR_INVALIDPOINTER;
	if (info->dwSize != sizeof *info)
		return DPNERR_INVALIDPARAM;
	if (info->dwGroupFlags & ~(DWORD)DPNGROUP_AUTODESTRUCT)
		return DPNERR_INVALIDFLAGS;
	EnterCriticalSection(&self->lock);
	if (!self->own || !self->host)
		return leave(self, not_there(self, DPNERR_NOCONNECTION));
	if (!(what = begin_change(self, context, handle, flags)))
		return leave(self, DPNERR_OUTOFMEMORY);
	what->group_context = group_context;
	if (is_hosting(self))
		add_group(self, info->dwGroupFlags, name, info->pvData, size, self->own->id, what->handle);
	else {
		start_letter(&made, ASKS_NEW_GROUP);
		put_number(&made, what->handle);
		put_number(&made, info->dwGroupFlags);
		put_number(&made, info->dwInfoFlags);
		holes[0] = put_hole(&made);
		holes[1] = put_hole(&made);
		fill_hole(&made, holes[0], name, text_size(name));
		fill_hole(&made, holes[1], info->pvData, size);
		say(self, self->host->line, &made);
		drop_letter(&made);
	}
	return finish_change(self, what, flags);
}

static HRESULT check_change(session *self, DWORD kind, DPNID group, DPNID player)
{
	const entry *const in = group_of(self, group), *const who = player_of(self, player);
	const membership *now;
	if (!in)
		return DPNERR_INVALIDGROUP;
	if (kind == GROUP_LEFT)
		return DPN_OK;
	if (!who)
		return DPNERR_INVALIDPLAYER;
	now = membership_of(self, in, who);
	return kind == PLAYER_IN_GROUP && now ? DPNERR_PLAYERALREADYINGROUP : kind == PLAYER_OUT_OF_GROUP && !now ? DPNERR_PLAYERNOTINGROUP : DPN_OK;
}

HRESULT session_change_group(session *self, DWORD kind, DPNID group, DPNID player, void *context, DPNHANDLE *handle, DWORD flags)
{
	operation *what;
	HRESULT status;
	letter made;
	EnterCriticalSection(&self->lock);
	if (!self->own || !self->host)
		return leave(self, not_there(self, DPNERR_NOCONNECTION));
	if (FAILED(status = check_change(self, kind, group, player)))
		return leave(self, status);
	if (!(what = begin_change(self, context, handle, flags)))
		return leave(self, DPNERR_OUTOFMEMORY);
	if (is_hosting(self))
		change_group(self, kind, group, player, self->own->id, what->handle);
	else {
		start_letter(&made, kind == GROUP_LEFT ? ASKS_END_GROUP : kind == PLAYER_IN_GROUP ? ASKS_JOIN_GROUP : ASKS_LEAVE_GROUP);
		put_number(&made, what->handle);
		put_number(&made, group);
		if (kind != GROUP_LEFT)
			put_number(&made, player);
		say(self, self->host->line, &made);
		drop_letter(&made);
	}
	return finish_change(self, what, flags);
}

/* ---- questions ---- */

/* The info of a player and that of a group look the same. */
C_ASSERT(sizeof(DPN_PLAYER_INFO) == sizeof(DPN_GROUP_INFO) && FIELD_OFFSET(DPN_PLAYER_INFO, dwPlayerFlags) == FIELD_OFFSET(DPN_GROUP_INFO, dwGroupFlags));

static HRESULT show_info(const entry *one, DWORD flags, DPN_PLAYER_INFO *out, DWORD *size)
{
	const DWORD names = text_size(one->name), needed = sizeof *out + names + one->data_size;
	const BOOL fits = *size >= needed;
	BYTE *const at = (BYTE *)(out + 1);
	*size = needed;
	if (!fits)
		return DPNERR_BUFFERTOOSMALL;
	*out = (DPN_PLAYER_INFO){.dwSize = sizeof *out, .dwInfoFlags = DPNINFO_NAME | DPNINFO_DATA, .dwDataSize = one->data_size, .dwPlayerFlags = flags};
	if (names)
		out->pwszName = memcpy(at, one->name, names);
	if (one->data_size)
		out->pvData = memcpy(at + names, one->data, one->data_size);
	return DPN_OK;
}

HRESULT session_get_info(session *self, DPNID id, DPN_PLAYER_INFO *out, DWORD *size)
{
	const entry *one;
	if (!size || (*size && !out))
		return DPNERR_INVALIDPOINTER;
	EnterCriticalSection(&self->lock);
	one = self->role == IS_CLIENT ? self->host : player_of(self, id);
	if (!one)
		return leave(self, not_there(self, DPNERR_INVALIDPLAYER));
	return leave(self, show_info(one, (one == self->own ? DPNPLAYER_LOCAL : 0) | (one == self->host ? DPNPLAYER_HOST : 0), out, size));
}

HRESULT session_get_group(session *self, DPNID id, DPN_GROUP_INFO *out, DWORD *size)
{
	const entry *one;
	if (!size || (*size && !out))
		return DPNERR_INVALIDPOINTER;
	EnterCriticalSection(&self->lock);
	if (!(one = group_of(self, id)))
		return leave(self, not_there(self, DPNERR_INVALIDGROUP));
	return leave(self, show_info(one, one->flags & ENTRY_AUTODESTRUCT ? DPNGROUP_AUTODESTRUCT : 0, (DPN_PLAYER_INFO *)out, size));
}

/* Writes as many as fit, and says how many there are. */
static HRESULT end_list(DWORD *count, DWORD found)
{
	const BOOL fits = *count >= found;
	*count = found;
	return fits ? DPN_OK : DPNERR_BUFFERTOOSMALL;
}

HRESULT session_list(session *self, DPNID *out, DWORD *count, DWORD flags)
{
	const entry *one;
	DWORD found = 0;
	if (!count || (*count && !out))
		return DPNERR_INVALIDPOINTER;
	if (!(flags & (DPNENUM_PLAYERS | DPNENUM_GROUPS)))
		return DPNERR_INVALIDFLAGS;
	EnterCriticalSection(&self->lock);
	if (!self->own)
		return leave(self, not_there(self, DPNERR_NOCONNECTION));
	for (one = self->entries; one; one = one->next) {
		if (!one->shown || !(flags & (one->flags & ENTRY_GROUP ? DPNENUM_GROUPS : DPNENUM_PLAYERS)))
			continue;
		if (found < *count)
			out[found] = one->id;
		++found;
	}
	return leave(self, end_list(count, found));
}

HRESULT session_members(session *self, DPNID group, DPNID *out, DWORD *count)
{
	const membership *each;
	DWORD found = 0;
	if (!count || (*count && !out))
		return DPNERR_INVALIDPOINTER;
	EnterCriticalSection(&self->lock);
	if (!group_of(self, group))
		return leave(self, not_there(self, DPNERR_INVALIDGROUP));
	for (each = self->memberships; each; each = each->next)
		if (each->group->id == group) {
			if (found < *count)
				out[found] = each->player->id;
			++found;
		}
	return leave(self, end_list(count, found));
}

HRESULT session_context(session *self, DPNID id, BOOL group, void **out)
{
	const entry *one;
	if (!out)
		return DPNERR_INVALIDPOINTER;
	EnterCriticalSection(&self->lock);
	one = group ? group_of(self, id) : player_of(self, id);
	*out = one ? one->context : NULL;
	return leave(self, one ? DPN_OK : not_there(self, group ? DPNERR_INVALIDGROUP : DPNERR_INVALIDPLAYER));
}

/* ---- the end of others ---- */

HRESULT session_expel(session *self, DPNID id, const void *data, DWORD size)
{
	entry *one;
	if (size && !data)
		return DPNERR_INVALIDPOINTER;
	EnterCriticalSection(&self->lock);
	if (!is_hosting(self))
		return leave(self, not_there(self, DPNERR_NOTHOST));
	if (!(one = player_of(self, id)) || one == self->own)
		return leave(self, DPNERR_INVALIDPLAYER);
	expel(self, one, data, size);
	SetEvent(self->wakes);
	return leave(self, DPN_OK);
}

HRESULT session_terminate(session *self, const void *data, DWORD size)
{
	DWORD hole;
	letter made;
	if (size && !data)
		return DPNERR_INVALIDPOINTER;
	EnterCriticalSection(&self->lock);
	if (!is_hosting(self))
		return leave(self, not_there(self, DPNERR_NOTHOST));
	start_letter(&made, SESSION_ENDS);
	hole = put_hole(&made);
	fill_hole(&made, hole, data, size);
	say_to_all(self, &made, NULL);
	drop_letter(&made);
	end_session(self, DPNERR_HOSTTERMINATEDSESSION, data, size);
	SetEvent(self->wakes);
	return leave(self, DPN_OK);
}
