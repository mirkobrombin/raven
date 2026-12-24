/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dplayx component: the object behind the interfaces. */
#include "dplay_session.h"

ULONG reference_session(session *self) { return InterlockedIncrement(&self->references); }

ULONG release_session(session *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	close_session(self);
	stop_wire(self);
	free_found(self->found);
	give_back(self->look_password);
	CloseHandle(self->answered);
	DeleteCriticalSection(&self->questions);
	DeleteCriticalSection(&self->lock);
	give_back(self);
	return 0;
}

HRESULT query_session(session *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same(iid, &IID_IUnknown) || same(iid, &IID_IDirectPlay2) || same(iid, &IID_IDirectPlay3) || same(iid, &IID_IDirectPlay4))
		*out = &self->doors[FALSE].face;
	else if (same(iid, &IID_IDirectPlay2A) || same(iid, &IID_IDirectPlay3A) || same(iid, &IID_IDirectPlay4A))
		*out = &self->doors[TRUE].face;
	else if (same(iid, &IID_IDirectPlay))
		*out = &self->first.face;
	else {
		*out = NULL;
		return E_NOINTERFACE;
	}
	reference_session(self);
	return S_OK;
}

HRESULT make_session(REFIID iid, void **out)
{
	session *const made = make_room(sizeof *made);
	HRESULT status;
	if (!made)
		return DPERR_OUTOFMEMORY;
	made->references = 1;
	made->last = &made->inbox;
	made->last_ping = GetTickCount();
	made->answered = CreateEventW(NULL, FALSE, FALSE, NULL);
	InitializeCriticalSection(&made->lock);
	InitializeCriticalSection(&made->questions);
	fill_tables(made);
	fill_first_table(made);
	status = query_session(made, iid, out);
	release_session(made);
	return status;
}

HRESULT choose_provider(session *self, const GUID *provider)
{
	if (self->ready)
		return DPERR_ALREADYINITIALIZED;
	if (!provider || !same(provider, &DPSPGUID_TCPIP))
		return DPERR_UNAVAILABLE;
	self->ready = self->asks = TRUE;
	return DP_OK;
}
