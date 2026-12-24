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
