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
