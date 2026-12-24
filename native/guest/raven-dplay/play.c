/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dplayx component: IDirectPlay2 to IDirectPlay4, whose ANSI and Unicode forms only differ in their texts. */
#include "dplay_session.h"

enum { LOOK_FOR = 5000, EVERYTHING = 0 };

static door *of_door(IDirectPlay4 *self) { return CONTAINING_RECORD(self, door, face); }
static session *owner_of(IDirectPlay4 *self) { return of_door(self)->owner; }

static HRESULT WINAPI play_query(IDirectPlay4 *self, REFIID iid, void **out) { return query_session(owner_of(self), iid, out); }
static ULONG WINAPI play_reference(IDirectPlay4 *self) { return reference_session(owner_of(self)); }
static ULONG WINAPI play_release(IDirectPlay4 *self) { return release_session(owner_of(self)); }

/* What every method starts with. */
#define READY(self) \
	do { \
		if (!owner_of(self)->ready) \
			return DPERR_UNINITIALIZED; \
	} while (0)

/* ---- the way to the network ---- */

static HRESULT WINAPI play_initialize(IDirectPlay4 *self, LPGUID provider)
{
	return choose_provider(owner_of(self), provider);
}

static HRESULT WINAPI play_connections(IDirectPlay4 *self, LPCGUID application, LPDPENUMCONNECTIONSCALLBACK each, LPVOID context, DWORD flags)
{
	const DPCOMPOUNDADDRESSELEMENT provider = {DPAID_ServiceProvider, sizeof(GUID), (void *)&DPSPGUID_TCPIP};
	const BOOL narrow = of_door(self)->narrow;
	DPNAME name = {sizeof name};
	BYTE address[96];
	DWORD size = sizeof address;
	HRESULT status;
	(void)application;
	if (!each)
		return DPERR_INVALIDPARAMS;
	if (flags & ~(DPCONNECTION_DIRECTPLAY | DPCONNECTION_DIRECTPLAYLOBBY))
		return DPERR_INVALIDFLAGS;
	if (flags == DPCONNECTION_DIRECTPLAYLOBBY)
		return DP_OK;
	if (FAILED(status = write_address(&provider, 1, address, &size)))
		return status;
	if (narrow)
		name.lpszShortNameA = (char *)"Internet TCP/IP Connection For DirectPlay";
	else
		name.lpszShortName = (WCHAR *)L"Internet TCP/IP Connection For DirectPlay";
	each(&DPSPGUID_TCPIP, address, size, &name, DPCONNECTION_DIRECTPLAY, context);
	return DP_OK;
}

static HRESULT WINAPI play_connection(IDirectPlay4 *self, LPVOID connection, DWORD flags)
{
	if (!connection)
		return DPERR_INVALIDPARAMS;
	if (flags)
		return DPERR_INVALIDFLAGS;
	return owner_of(self)->ready ? DPERR_ALREADYINITIALIZED : use_address(owner_of(self), connection);
}

/* ---- sessions ---- */

/* A session as programs get it, in memory of its own. */
static DPSESSIONDESC2 *show_session(const DPSESSIONDESC2 *about, const WCHAR *name, const WCHAR *password, BOOL narrow)
{
	sheet counted = {0}, made = {0};
	lay_session(&counted, about, name, password, narrow);
	if (!(made.bytes = make_room(made.room = counted.size)))
		return NULL;
	return lay_session(&made, about, name, password, narrow);
}

static void look_on(session *self, const GUID *application, const WCHAR *password, DWORD flags, DWORD every)
{
	EnterCriticalSection(&self->lock);
	self->looked_for = *application;
	give_back(self->look_password);
	self->look_password = copy_text(password);
	self->look_flags = flags & (DPENUMSESSIONS_AVAILABLE | DPENUMSESSIONS_ALL | DPENUMSESSIONS_PASSWORDREQUIRED);
	self->look_every = every;
	if (!self->looking) {
		self->looking = TRUE;
		look_for_sessions(self);
	}
	LeaveCriticalSection(&self->lock);
	wake_wire(self);
}

/* The sessions a background enumeration knows, without those that have been silent. */
static found_session *known_sessions(session *self)
{
	found_session *list = NULL, **last = &list, *copy, **link, *one;
	const DWORD now = GetTickCount();
	EnterCriticalSection(&self->lock);
	for (link = &self->found; (one = *link);)
		if (now - one->heard > 3 * self->look_every) {
			*link = one->next;
			one->next = NULL;
			free_found(one);
		} else {
			if ((copy = make_room(sizeof *copy))) {
				*copy = *one;
				copy->name = copy_text(one->name);
				copy->next = NULL;
				*last = copy;
				last = &copy->next;
			}
			link = &one->next;
		}
	LeaveCriticalSection(&self->lock);
	return list;
}

static HRESULT WINAPI play_sessions(IDirectPlay4 *self, LPDPSESSIONDESC2 wanted, DWORD timeout, LPDPENUMSESSIONSCALLBACK2 each, LPVOID context, DWORD flags)
{
	session *const owner = owner_of(self);
	const BOOL narrow = of_door(self)->narrow;
	found_session *list, *one;
	WCHAR *password;
	HRESULT status = DP_OK;
	BOOL again = TRUE;
	READY(self);
	if (flags & DPENUMSESSIONS_STOPASYNC) {
		EnterCriticalSection(&owner->lock);
		owner->looking = FALSE;
		LeaveCriticalSection(&owner->lock);
		return DP_OK;
	}
	if (!wanted || !each)
		return DPERR_INVALIDPARAMS;
	if (wanted->dwSize != sizeof *wanted)
		return DPERR_INVALIDPARAMS;
	if (owner->open)
		return DPERR_GENERIC;
	if (owner->asks && FAILED(status = ask_place(owner)))
		return status;
	password = widen(wanted->lpszPassword, narrow);
	if (!timeout)
		timeout = LOOK_FOR;
	while (again && SUCCEEDED(status)) {
		if (flags & DPENUMSESSIONS_ASYNC) {
			if (FAILED(status = start_wire(owner)))
				break;
			look_on(owner, &wanted->guidApplication, password, flags, timeout);
			list = known_sessions(owner);
		} else if (FAILED(status = find_sessions(owner, &wanted->guidApplication, password, flags, timeout, &list)))
			break;
		for (one = list; one && again; one = one->next) {
			DPSESSIONDESC2 *const shown = show_session(&one->about, one->name, NULL, narrow);
			if (shown)
				again = each(shown, &timeout, 0, context);
			give_back(shown);
		}
		if (again)
			again = each(NULL, &timeout, DPESC_TIMEDOUT, context) && !(flags & DPENUMSESSIONS_ASYNC);
		free_found(list);
	}
	give_back(password);
	return status;
}

static HRESULT WINAPI play_open(IDirectPlay4 *self, LPDPSESSIONDESC2 about, DWORD flags)
{
	const BOOL narrow = of_door(self)->narrow;
	const DWORD way = flags & (DPOPEN_CREATE | DPOPEN_JOIN);
	WCHAR *name, *password;
	HRESULT status;
	READY(self);
	if (!about || about->dwSize != sizeof *about)
		return DPERR_INVALIDPARAMS;
	if (flags & ~(DPOPEN_CREATE | DPOPEN_JOIN | DPOPEN_RETURNSTATUS) || (way != DPOPEN_CREATE && way != DPOPEN_JOIN))
		return DPERR_INVALIDFLAGS;
	if (about->dwFlags & DPSESSION_SECURESERVER)
		return DPERR_CANTLOADSECURITYPACKAGE;
	name = widen(about->lpszSessionName, narrow);
	password = widen(about->lpszPassword, narrow);
	status = open_session(owner_of(self), about, name, password, flags);
	give_back(name);
	give_back(password);
	return status;
}

static HRESULT WINAPI play_open_secure(IDirectPlay4 *self, LPCDPSESSIONDESC2 about, DWORD flags, LPCDPSECURITYDESC security, LPCDPCREDENTIALS credentials)
{
	return security || credentials ? DPERR_CANTLOADSECURITYPACKAGE : play_open(self, (DPSESSIONDESC2 *)about, flags);
}

static HRESULT WINAPI play_close(IDirectPlay4 *self)
{
	READY(self);
	return close_session(owner_of(self));
}

static HRESULT WINAPI play_about(IDirectPlay4 *self, LPVOID data, LPDWORD size)
{
	session *const owner = owner_of(self);
	sheet made = {data, size ? *size : 0};
	HRESULT status = DPERR_NOSESSIONS;
	DPSESSIONDESC2 about;
	READY(self);
	if (!size)
		return DPERR_INVALIDPARAMS;
	EnterCriticalSection(&owner->lock);
	if (owner->open) {
		about = owner->about;
		about.dwCurrentPlayers = count_players(owner);
		lay_session(&made, &about, owner->name, owner->password, of_door(self)->narrow);
		status = finish_sheet(&made, size);
	}
	LeaveCriticalSection(&owner->lock);
	return status;
}

static HRESULT WINAPI play_set_about(IDirectPlay4 *self, LPDPSESSIONDESC2 about, DWORD flags)
{
	session *const owner = owner_of(self);
	const BOOL narrow = of_door(self)->narrow;
	/* The rest of a session stays as it was made. */
	const DWORD fixed = DPSESSION_NOMESSAGEID | DPSESSION_CLIENTSERVER | DPSESSION_MULTICASTSERVER | DPSESSION_SECURESERVER | DPSESSION_DIRECTPLAYPROTOCOL;
	envelope message = {.kind = DPSYS_SETSESSIONDESC};
	HRESULT status = DP_OK;
	letter what;
	DWORD at;
	READY(self);
	if (!about || about->dwSize != sizeof *about)
		return DPERR_INVALIDPARAMS;
	if (flags)
		return DPERR_INVALIDFLAGS;
	EnterCriticalSection(&owner->lock);
	if (!owner->open)
		status = DPERR_NOSESSIONS;
	else if (!owner->hosting)
		status = DPERR_ACCESSDENIED;
	else if (about->dwMaxPlayers && about->dwMaxPlayers < count_players(owner))
		status = DPERR_INVALIDPARAMS;
	else {
		owner->about.dwFlags = (owner->about.dwFlags & fixed) | (about->dwFlags & ~fixed);
		owner->about.dwMaxPlayers = about->dwMaxPlayers;
		owner->about.dwUser1 = about->dwUser1;
		owner->about.dwUser2 = about->dwUser2;
		owner->about.dwUser3 = about->dwUser3;
		owner->about.dwUser4 = about->dwUser4;
		give_back(owner->name);
		give_back(owner->password);
		owner->name = widen(about->lpszSessionName, narrow);
		owner->password = widen(about->lpszPassword, narrow);
		start_letter(&what, SESSION_CHANGED);
		put_number(&what, 0);
		at = put_number(&what, 0);
		put_number(&what, 0);
		put_about(&what, owner);
		set_number(&what, at, put_text(&what, owner->name));
		set_number(&what, at + 4, put_text(&what, owner->password));
		send_to_all(owner, &what);
		message.about = owner->about;
		message.about.dwCurrentPlayers = count_players(owner);
		message.names[0] = owner->name;
		message.names[1] = owner->password;
		notify(owner, &message, 0);
	}
	LeaveCriticalSection(&owner->lock);
	return status;
}

/* ---- players and groups ---- */

/* Makes the names of a program wide for as long as one call takes. */
typedef struct {
	WCHAR *brief, *formal;
} given_names;

static given_names take_names(IDirectPlay4 *self, const DPNAME *name)
{
	const BOOL narrow = of_door(self)->narrow;
	return name ? (given_names){widen(name->lpszShortName, narrow), widen(name->lpszLongName, narrow)} : (given_names){0};
}

static HRESULT create(IDirectPlay4 *self, BOOL group, DPID parent, DPID *id, const DPNAME *name, HANDLE rings, const void *data, DWORD size, DWORD flags)
{
	given_names names;
	HRESULT status;
	READY(self);
	if (!id || (name && name->dwSize != sizeof *name) || (size && !data))
		return DPERR_INVALIDPARAMS;
	names = take_names(self, name);
	status = create_member(owner_of(self), group, parent, id, names.brief, names.formal, rings, data, size, flags);
	give_back(names.brief);
	give_back(names.formal);
	return status;
}

static HRESULT WINAPI play_new_player(IDirectPlay4 *self, LPDPID id, LPDPNAME name, HANDLE rings, LPVOID data, DWORD size, DWORD flags)
{
	return flags & ~(DPPLAYER_SERVERPLAYER | DPPLAYER_SPECTATOR) ? DPERR_INVALIDFLAGS : create(self, FALSE, 0, id, name, rings, data, size, flags);
}

static HRESULT WINAPI play_new_group(IDirectPlay4 *self, LPDPID id, LPDPNAME name, LPVOID data, DWORD size, DWORD flags)
{
	return flags & ~(DPGROUP_STAGINGAREA | DPGROUP_HIDDEN) ? DPERR_INVALIDFLAGS : create(self, TRUE, 0, id, name, NULL, data, size, flags);
}

static HRESULT WINAPI play_new_inner(IDirectPlay4 *self, DPID parent, LPDPID id, LPDPNAME name, LPVOID data, DWORD size, DWORD flags)
{
	if (flags & ~(DPGROUP_STAGINGAREA | DPGROUP_HIDDEN))
		return DPERR_INVALIDFLAGS;
	return parent ? create(self, TRUE, parent, id, name, NULL, data, size, flags) : DPERR_INVALIDGROUP;
}

#define PASS(name, arguments, call) \
static HRESULT WINAPI name arguments \
{ \
	READY(self); \
	return call; \
}

PASS(play_end_player, (IDirectPlay4 *self, DPID id), destroy_member(owner_of(self), FALSE, id))
PASS(play_end_group, (IDirectPlay4 *self, DPID id), destroy_member(owner_of(self), TRUE, id))
PASS(play_add_player, (IDirectPlay4 *self, DPID group, DPID id), change_group(owner_of(self), group, id, FALSE, TRUE))
PASS(play_remove_player, (IDirectPlay4 *self, DPID group, DPID id), change_group(owner_of(self), group, id, FALSE, FALSE))
PASS(play_add_group, (IDirectPlay4 *self, DPID group, DPID id), change_group(owner_of(self), group, id, TRUE, TRUE))
PASS(play_remove_group, (IDirectPlay4 *self, DPID group, DPID id), change_group(owner_of(self), group, id, TRUE, FALSE))
PASS(play_set_player_data, (IDirectPlay4 *self, DPID id, LPVOID data, DWORD size, DWORD flags), change_data(owner_of(self), FALSE, id, data, size, flags))
PASS(play_set_group_data, (IDirectPlay4 *self, DPID id, LPVOID data, DWORD size, DWORD flags), change_data(owner_of(self), TRUE, id, data, size, flags))

static HRESULT rename_one(IDirectPlay4 *self, BOOL group, DPID id, const DPNAME *name, DWORD flags)
{
	given_names names;
	HRESULT status;
	READY(self);
	names = take_names(self, name);
	status = rename_member(owner_of(self), group, id, names.brief, names.formal, flags);
	give_back(names.brief);
	give_back(names.formal);
	return status;
}

static HRESULT WINAPI play_name_player(IDirectPlay4 *self, DPID id, LPDPNAME name, DWORD flags) { return rename_one(self, FALSE, id, name, flags); }
static HRESULT WINAPI play_name_group(IDirectPlay4 *self, DPID id, LPDPNAME name, DWORD flags) { return rename_one(self, TRUE, id, name, flags); }

/* The player or group a question is about, with the lock taken when there is one. */
static member *enter_member(session *self, BOOL group, DPID id, HRESULT *status)
{
	member *one;
	EnterCriticalSection(&self->lock);
	one = group ? group_of(self, id) : player_of(self, id);
	*status = !self->open ? DPERR_NOSESSIONS : group ? DPERR_INVALIDGROUP : DPERR_INVALIDPLAYER;
	if (one && !(one->flags & IS_SYSTEM)) {
		*status = DP_OK;
		return one;
	}
	LeaveCriticalSection(&self->lock);
	return NULL;
}

static HRESULT tell_data(IDirectPlay4 *self, BOOL group, DPID id, void *data, DWORD *size, DWORD flags)
{
	session *const owner = owner_of(self);
	sheet made = {data, size ? *size : 0};
	HRESULT status;
	member *one;
	READY(self);
	if (!size)
		return DPERR_INVALIDPARAMS;
	if (!(one = enter_member(owner, group, id, &status)))
		return status;
	lay(&made, one->data[flags & DPGET_LOCAL].bytes, one->data[flags & DPGET_LOCAL].size);
	if (made.size)
		status = finish_sheet(&made, size);
	else
		*size = 0;
	LeaveCriticalSection(&owner->lock);
	return status;
}

static HRESULT WINAPI play_player_data(IDirectPlay4 *self, DPID id, LPVOID data, LPDWORD size, DWORD flags) { return tell_data(self, FALSE, id, data, size, flags); }
static HRESULT WINAPI play_group_data(IDirectPlay4 *self, DPID id, LPVOID data, LPDWORD size, DWORD flags) { return tell_data(self, TRUE, id, data, size, flags); }

static HRESULT tell_name(IDirectPlay4 *self, BOOL group, DPID id, void *data, DWORD *size)
{
	session *const owner = owner_of(self);
	const BOOL narrow = of_door(self)->narrow;
	sheet made = {data, size ? *size : 0};
	DPNAME name = {sizeof name}, *place;
	HRESULT status;
	member *one;
	READY(self);
	if (!size)
		return DPERR_INVALIDPARAMS;
	if (!(one = enter_member(owner, group, id, &status)))
		return status;
	place = lay(&made, NULL, sizeof name);
	name.lpszShortName = lay_text(&made, one->names[0], narrow);
	name.lpszLongName = lay_text(&made, one->names[1], narrow);
	if (place)
		*place = name;
	status = finish_sheet(&made, size);
	LeaveCriticalSection(&owner->lock);
	return status;
}

static HRESULT WINAPI play_player_name(IDirectPlay4 *self, DPID id, LPVOID data, LPDWORD size) { return tell_name(self, FALSE, id, data, size); }
static HRESULT WINAPI play_group_name(IDirectPlay4 *self, DPID id, LPVOID data, LPDWORD size) { return tell_name(self, TRUE, id, data, size); }

typedef enum { FLAGS, PARENT, OWNER } question;
static HRESULT tell_number(IDirectPlay4 *self, BOOL group, DPID id, DWORD *out, question which)
{
	HRESULT status;
	member *one;
	READY(self);
	if (!out)
		return DPERR_INVALIDPARAMS;
	if (!(one = enter_member(owner_of(self), group, id, &status)))
		return status;
	*out = which == FLAGS ? shown_flags(one) : which == PARENT ? one->parent : one->owner;
	LeaveCriticalSection(&owner_of(self)->lock);
	return DP_OK;
}

static HRESULT WINAPI play_player_flags(IDirectPlay4 *self, DPID id, LPDWORD out) { return tell_number(self, FALSE, id, out, FLAGS); }
static HRESULT WINAPI play_group_flags(IDirectPlay4 *self, DPID id, LPDWORD out) { return tell_number(self, TRUE, id, out, FLAGS); }
static HRESULT WINAPI play_group_parent(IDirectPlay4 *self, DPID id, LPDPID out) { return tell_number(self, TRUE, id, out, PARENT); }
static HRESULT WINAPI play_group_owner(IDirectPlay4 *self, DPID id, LPDPID out) { return tell_number(self, TRUE, id, out, OWNER); }

static HRESULT WINAPI play_set_group_owner(IDirectPlay4 *self, DPID id, DPID owner)
{
	session *const all = owner_of(self);
	HRESULT status;
	member *one;
	READY(self);
	if (!(one = enter_member(all, TRUE, id, &status)))
		return status;
	/* Only this machine knows about it, as no message says who owns a group. */
	if (!player_of(all, owner))
		status = DPERR_INVALIDPLAYER;
	else {
		const envelope message = {.kind = DPSYS_SETGROUPOWNER, .id = id, .other = owner, .type = one->owner};
		one->owner = owner;
		notify(all, &message, 0);
	}
	LeaveCriticalSection(&all->lock);
	return status;
}

/* ---- lists ---- */

typedef struct {
	DWORD id, type, flags;
	WCHAR *names[2];
} listed;

typedef enum { ALL_PLAYERS, TOP_GROUPS, PLAYERS_OF_GROUP, GROUPS_OF_GROUP } listing;

static BOOL wanted_here(const member *one, const member *group, listing which, DWORD flags, DWORD *extra)
{
	const DWORD kinds = DPENUMPLAYERS_SERVERPLAYER | DPENUMPLAYERS_SPECTATOR | DPENUMGROUPS_STAGINGAREA | DPENUMGROUPS_HIDDEN;
	*extra = 0;
	if (one->awaited || (one->flags & IS_SYSTEM))
		return FALSE;
	switch (which) {
	case ALL_PLAYERS:
		if (one->group && !(flags & DPENUMPLAYERS_GROUP))
			return FALSE;
		break;
	case TOP_GROUPS:
		if (!one->group || one->parent)
			return FALSE;
		break;
	case PLAYERS_OF_GROUP:
		if (one->group || !has_id(&group->players, one->id))
			return FALSE;
		break;
	case GROUPS_OF_GROUP:
		if (has_id(&group->shortcuts, one->id))
			*extra = DPENUMGROUPS_SHORTCUT;
		else if (!one->group || one->parent != group->id || (flags & DPENUMGROUPS_SHORTCUT))
			return FALSE;
		break;
	}
	if ((flags & kinds) && !(one->shown & flags & kinds))
		return FALSE;
	if ((flags & DPENUMPLAYERS_LOCAL) && !(one->flags & IS_LOCAL))
		return FALSE;
	return !(flags & DPENUMPLAYERS_REMOTE) || !(one->flags & IS_LOCAL);
}

/* The players of a session that was found and not joined, which its host tells. */
static HRESULT visit(session *self, const GUID *instance, member **out)
{
	const found_session *one;
	SOCKADDR_IN host = {0};
	HRESULT status;
	letter what;
	EnterCriticalSection(&self->lock);
	for (one = self->found; one && !same(&one->about.guidInstance, instance); one = one->next)
		;
	if (one && !self->open) {
		host = one->host;
		self->visiting = TRUE;
	}
	status = self->open ? DPERR_GENERIC : one ? DP_OK : DPERR_NOSESSIONS;
	LeaveCriticalSection(&self->lock);
	if (FAILED(status))
		return status;
	start_letter(&what, LIST_PLAYERS);
	status = ask_host(self, &what, &host, ROSTER, LOOK_FOR);
	EnterCriticalSection(&self->lock);
	*out = self->visited;
	self->visited = NULL;
	self->visiting = FALSE;
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT list_members(IDirectPlay4 *self, listing which, DPID id, const GUID *instance, LPDPENUMPLAYERSCALLBACK2 each, void *context, DWORD flags)
{
	session *const owner = owner_of(self);
	const BOOL narrow = of_door(self)->narrow, abroad = (flags & DPENUMPLAYERS_SESSION) != 0;
	const member *one, *group = NULL, *first;
	member *visited = NULL;
	DWORD count = 0, index = 0, extra;
	HRESULT status;
	listed *list;
	BOOL more = TRUE;
	READY(self);
	if (!each)
		return DPERR_INVALIDPARAMS;
	if (abroad && (!instance || FAILED(status = visit(owner, instance, &visited))))
		return instance ? status : DPERR_INVALIDPARAMS;
	EnterCriticalSection(&owner->lock);
	first = abroad ? visited : owner->members;
	status = abroad || owner->open ? DP_OK : DPERR_NOSESSIONS;
	if (which == PLAYERS_OF_GROUP || which == GROUPS_OF_GROUP) {
		for (group = first; group && !(group->group && group->id == id && !group->awaited); group = group->next)
			;
		if (!group && SUCCEEDED(status))
			status = DPERR_INVALIDGROUP;
	}
	for (one = first; one; one = one->next)
		++count;
	if (!(list = make_room((count + 1) * sizeof *list)) && SUCCEEDED(status))
		status = DPERR_OUTOFMEMORY;
	/* The program may change the session from its function, so it goes through a copy. */
	count = 0;
	for (one = first; one && SUCCEEDED(status); one = one->next)
		if (wanted_here(one, group, which, flags, &extra))
			list[count++] = (listed){one->id, one->group ? DPPLAYERTYPE_GROUP : DPPLAYERTYPE_PLAYER,
				shown_flags(one) | extra | (one->flags & IS_LOCAL ? 0 : DPENUMPLAYERS_REMOTE), {copy_text(one->names[0]), copy_text(one->names[1])}};
	LeaveCriticalSection(&owner->lock);
	for (index = 0; index < count; ++index) {
		sheet texts = {0};
		DPNAME name = {sizeof name};
		lay_text(&texts, list[index].names[0], narrow);
		lay_text(&texts, list[index].names[1], narrow);
		texts.room = texts.size;
		texts.size = 0;
		if (more && (!texts.room || (texts.bytes = make_room(texts.room)))) {
			name.lpszShortName = lay_text(&texts, list[index].names[0], narrow);
			name.lpszLongName = lay_text(&texts, list[index].names[1], narrow);
			more = each(list[index].id, list[index].type, &name, list[index].flags, context);
			give_back(texts.bytes);
		}
		give_back(list[index].names[0]);
		give_back(list[index].names[1]);
	}
	give_back(list);
	while (visited) {
		member *const next = visited->next;
		free_member(visited);
		visited = next;
	}
	return status;
}

static HRESULT WINAPI play_players(IDirectPlay4 *self, LPGUID instance, LPDPENUMPLAYERSCALLBACK2 each, LPVOID context, DWORD flags)
{
	return list_members(self, ALL_PLAYERS, 0, instance, each, context, flags);
}

static HRESULT WINAPI play_groups(IDirectPlay4 *self, LPGUID instance, LPDPENUMPLAYERSCALLBACK2 each, LPVOID context, DWORD flags)
{
	return list_members(self, TOP_GROUPS, 0, instance, each, context, flags);
}

static HRESULT WINAPI play_group_players(IDirectPlay4 *self, DPID group, LPGUID instance, LPDPENUMPLAYERSCALLBACK2 each, LPVOID context, DWORD flags)
{
	return list_members(self, PLAYERS_OF_GROUP, group, instance, each, context, flags);
}

static HRESULT WINAPI play_group_groups(IDirectPlay4 *self, DPID group, LPGUID instance, LPDPENUMPLAYERSCALLBACK2 each, LPVOID context, DWORD flags)
{
	return list_members(self, GROUPS_OF_GROUP, group, instance, each, context, flags);
}

/* ---- messages ---- */

static HRESULT WINAPI play_receive(IDirectPlay4 *self, LPDPID from, LPDPID to, DWORD flags, LPVOID data, LPDWORD size)
{
	session *const owner = owner_of(self);
	HRESULT status;
	READY(self);
	if (!from || !to || !size)
		return DPERR_INVALIDPARAMS;
	if (flags & ~(DPRECEIVE_ALL | DPRECEIVE_TOPLAYER | DPRECEIVE_FROMPLAYER | DPRECEIVE_PEEK))
		return DPERR_INVALIDFLAGS;
	EnterCriticalSection(&owner->lock);
	status = owner->open ? take_message(owner, of_door(self)->narrow, FALSE, from, to, flags, data, size) : DPERR_NOSESSIONS;
	LeaveCriticalSection(&owner->lock);
	return status;
}

PASS(play_send, (IDirectPlay4 *self, DPID from, DPID to, DWORD flags, LPVOID data, DWORD size), post_message(owner_of(self), from, to, flags, data, size))

/* Everything leaves at once, so a program that does not wait hears about the end right away. */
static HRESULT WINAPI play_send_later(IDirectPlay4 *self, DPID from, DPID to, DWORD flags, LPVOID data, DWORD size, DWORD priority, DWORD timeout,
	LPVOID context, LPDWORD id)
{
	session *const owner = owner_of(self);
	const DWORD start = GetTickCount();
	envelope message = {.kind = DPSYS_SENDCOMPLETE, .id = from, .other = to, .flags = flags, .priority = priority, .timeout = timeout, .context = context};
	HRESULT status;
	READY(self);
	if (priority > DPSEND_MAX_PRIORITY)
		return DPERR_INVALIDPRIORITY;
	status = post_message(owner, from, to, flags, data, size);
	if (!(flags & DPSEND_ASYNC) || FAILED(status))
		return status;
	EnterCriticalSection(&owner->lock);
	message.message = ++owner->sent;
	message.spent = GetTickCount() - start;
	if (id)
		*id = message.message;
	if (!(flags & DPSEND_NOSENDCOMPLETEMSG))
		deliver(owner, &message, from);
	LeaveCriticalSection(&owner->lock);
	return DPERR_PENDING;
}

static HRESULT WINAPI play_chat(IDirectPlay4 *self, DPID from, DPID to, DWORD flags, LPDPCHAT chat)
{
	WCHAR *text;
	HRESULT status;
	READY(self);
	if (!chat || chat->dwSize != sizeof *chat)
		return DPERR_INVALIDPARAMS;
	text = widen(chat->lpszMessage, of_door(self)->narrow);
	status = post_chat(owner_of(self), from, to, flags, text);
	give_back(text);
	return status;
}

static HRESULT WINAPI play_queue(IDirectPlay4 *self, DPID from, DPID to, DWORD flags, LPDWORD messages, LPDWORD bytes)
{
	session *const owner = owner_of(self);
	DWORD count = 0, size = 0;
	READY(self);
	if ((flags & (DPMESSAGEQUEUE_SEND | DPMESSAGEQUEUE_RECEIVE)) == (DPMESSAGEQUEUE_SEND | DPMESSAGEQUEUE_RECEIVE))
		return DPERR_INVALIDFLAGS;
	EnterCriticalSection(&owner->lock);
	if (flags & DPMESSAGEQUEUE_RECEIVE)
		count_messages(owner, of_door(self)->narrow, from, to, &count, &size);
	LeaveCriticalSection(&owner->lock);
	if (messages)
		*messages = count;
	if (bytes)
		*bytes = size;
	return DP_OK;
}

static HRESULT WINAPI play_count(IDirectPlay4 *self, DPID id, LPDWORD count)
{
	session *const owner = owner_of(self);
	HRESULT status = DP_OK;
	READY(self);
	if (!count)
		return DPERR_INVALIDPARAMS;
	if (id && !enter_member(owner, FALSE, id, &status))
		return status;
	if (id)
		LeaveCriticalSection(&owner->lock);
	return play_queue(self, 0, id, DPMESSAGEQUEUE_RECEIVE, count, NULL);
}

static HRESULT WINAPI play_cancel(IDirectPlay4 *self, DWORD id, DWORD flags)
{
	READY(self);
	return flags ? DPERR_INVALIDFLAGS : id ? DPERR_UNKNOWNMESSAGE : DP_OK;
}

static HRESULT WINAPI play_cancel_some(IDirectPlay4 *self, DWORD least, DWORD most, DWORD flags)
{
	READY(self);
	return flags ? DPERR_INVALIDFLAGS : least > most ? DPERR_INVALIDPARAMS : DP_OK;
}

/* ---- what the network can do ---- */

static HRESULT WINAPI play_caps(IDirectPlay4 *self, LPDPCAPS caps, DWORD flags)
{
	enum { MANY = 0x10000, ANSWER = 5000, HEAD_AND_NAMES = HEAD + 8 };
	READY(self);
	if (!caps || caps->dwSize != sizeof *caps)
		return DPERR_INVALIDPARAMS;
	if (flags & ~DPGETCAPS_GUARANTEED)
		return DPERR_INVALIDFLAGS;
	*caps = (DPCAPS){sizeof *caps, DPCAPS_GUARANTEEDSUPPORTED | DPCAPS_ASYNCSUPPORTED | (owner_of(self)->hosting ? DPCAPS_ISHOST : 0)};
	caps->dwMaxBufferSize = (flags & DPGETCAPS_GUARANTEED ? LARGEST_MESSAGE : LARGEST_DATAGRAM) - HEAD_AND_NAMES;
	caps->dwMaxPlayers = caps->dwMaxLocalPlayers = MANY;
	caps->dwHeaderLength = HEAD_AND_NAMES;
	caps->dwTimeout = ANSWER;
	return DP_OK;
}

static HRESULT WINAPI play_player_caps(IDirectPlay4 *self, DPID id, LPDPCAPS caps, DWORD flags)
{
	session *const owner = owner_of(self);
	HRESULT status;
	member *one;
	BOOL local;
	READY(self);
	if (!(one = enter_member(owner, FALSE, id, &status)))
		return status;
	local = (one->flags & IS_LOCAL) != 0;
	LeaveCriticalSection(&owner->lock);
	if (SUCCEEDED(status = play_caps(self, caps, flags)) && local)
		caps->dwFlags |= DPPLAYERCAPS_LOCAL;
	return status;
}

static HRESULT WINAPI play_address(IDirectPlay4 *self, DPID id, LPVOID data, LPDWORD size)
{
	session *const owner = owner_of(self);
	struct in_addr place = {0};
	char text[256] = "";
	WCHAR wide[256];
	HRESULT status;
	member *one;
	READY(self);
	if (!size)
		return DPERR_INVALIDPARAMS;
	if (id && !(one = enter_member(owner, FALSE, id, &status)))
		return status;
	if (id) {
		if (!(one->flags & IS_LOCAL))
			place = one->places[0].sin_addr;
		LeaveCriticalSection(&owner->lock);
	}
	if (!place.s_addr) {
		const struct hostent *own;
		if (!gethostname(text, sizeof text) && (own = gethostbyname(text)) && own->h_addrtype == AF_INET && own->h_addr_list[0])
			memcpy(&place, own->h_addr_list[0], sizeof place);
		else
			place.s_addr = htonl(INADDR_LOOPBACK);
	}
	lstrcpynA(text, inet_ntoa(place), sizeof text);
	MultiByteToWideChar(CP_ACP, 0, text, -1, wide, 256);
	{
		const DPCOMPOUNDADDRESSELEMENT parts[] = {{DPAID_ServiceProvider, sizeof(GUID), (void *)&DPSPGUID_TCPIP},
			{DPAID_INet, lstrlenA(text) + 1, text}, {DPAID_INetW, (lstrlenW(wide) + 1) * sizeof *wide, wide}};
		return write_address(parts, 3, data, size);
	}
}

/* ---- what needs a lobby or user accounts ---- */

static HRESULT WINAPI play_group_settings(IDirectPlay4 *self, DWORD flags, DPID group, LPVOID data, LPDWORD size)
{
	(void)self, (void)flags, (void)group, (void)data, (void)size;
	return DPERR_UNSUPPORTED;
}

static HRESULT WINAPI play_set_group_settings(IDirectPlay4 *self, DWORD flags, DPID group, LPDPLCONNECTION settings)
{
	(void)self, (void)flags, (void)group, (void)settings;
	return DPERR_UNSUPPORTED;
}

static HRESULT WINAPI play_start(IDirectPlay4 *self, DWORD flags, DPID group) { return (void)self, (void)flags, (void)group, DPERR_UNSUPPORTED; }

static HRESULT WINAPI play_account(IDirectPlay4 *self, DPID id, DWORD flags, LPVOID data, LPDWORD size)
{
	(void)self, (void)id, (void)flags, (void)data, (void)size;
	return DPERR_UNSUPPORTED;
}

static IDirectPlay4Vtbl play_table = {
	.QueryInterface = play_query, .AddRef = play_reference, .Release = play_release, .AddPlayerToGroup = play_add_player, .Close = play_close,
	.CreateGroup = play_new_group, .CreatePlayer = play_new_player, .DeletePlayerFromGroup = play_remove_player, .DestroyGroup = play_end_group,
	.DestroyPlayer = play_end_player, .EnumGroupPlayers = play_group_players, .EnumGroups = play_groups, .EnumPlayers = play_players,
	.EnumSessions = play_sessions, .GetCaps = play_caps, .GetGroupData = play_group_data, .GetGroupName = play_group_name,
	.GetMessageCount = play_count, .GetPlayerAddress = play_address, .GetPlayerCaps = play_player_caps, .GetPlayerData = play_player_data,
	.GetPlayerName = play_player_name, .GetSessionDesc = play_about, .Initialize = play_initialize, .Open = play_open, .Receive = play_receive,
	.Send = play_send, .SetGroupData = play_set_group_data, .SetGroupName = play_name_group, .SetPlayerData = play_set_player_data,
	.SetPlayerName = play_name_player, .SetSessionDesc = play_set_about, .AddGroupToGroup = play_add_group, .CreateGroupInGroup = play_new_inner,
	.DeleteGroupFromGroup = play_remove_group, .EnumConnections = play_connections, .EnumGroupsInGroup = play_group_groups,
	.GetGroupConnectionSettings = play_group_settings, .InitializeConnection = play_connection, .SecureOpen = play_open_secure,
	.SendChatMessage = play_chat, .SetGroupConnectionSettings = play_set_group_settings, .StartSession = play_start, .GetGroupFlags = play_group_flags,
	.GetGroupParent = play_group_parent, .GetPlayerAccount = play_account, .GetPlayerFlags = play_player_flags, .GetGroupOwner = play_group_owner,
	.SetGroupOwner = play_set_group_owner, .SendEx = play_send_later, .GetMessageQueue = play_queue, .CancelMessage = play_cancel,
	.CancelPriority = play_cancel_some};

void fill_tables(session *self)
{
	int index;
	for (index = 0; index < 2; ++index) {
		self->doors[index].face.lpVtbl = &play_table;
		self->doors[index].owner = self;
		self->doors[index].narrow = index;
	}
}
