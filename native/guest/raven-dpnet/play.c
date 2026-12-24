/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: what peers, clients and servers have in common for the program. */
#include "session.h"
#include <iphlpapi.h>

static HRESULT leave(session *self, HRESULT status)
{
	LeaveCriticalSection(&self->lock);
	return status;
}

/* ---- the object ---- */

static void use_caps(session *self)
{
	const DPN_CAPS_EX *const caps = &self->caps;
	self->limits = (line_limits){caps->dwConnectTimeout, caps->dwConnectRetries, caps->dwTimeoutUntilKeepAlive, caps->dwMaxRecvMsgSize, caps->dwNumSendRetries,
		caps->dwMaxSendRetryInterval, caps->dwNumHardDisconnectSends, caps->dwMaxHardDisconnectPeriod};
}

/* What a program sees before it changes it. */
static void reset(session *self)
{
	self->caps = (DPN_CAPS_EX){sizeof self->caps, 0, 200, 14, 25000, 0xffffffff, 10, 5000, 7, 25, 3, 500};
	self->provider = (DPN_SP_CAPS){sizeof self->provider, DPNSPCAPS_SUPPORTSDPNSRV | DPNSPCAPS_SUPPORTSBROADCAST | DPNSPCAPS_SUPPORTSALLADAPTERS |
		DPNSPCAPS_SUPPORTSTHREADPOOL, 1, 5, 1500, 1500, LARGEST_QUERY, 1, 0x2000};
	use_caps(self);
	drop_description(&self->about);
	drop_description(&self->wanted);
	give_back(self->name);
	give_back(self->data);
	give_back(self->hello);
	self->name = NULL;
	self->data = self->hello = NULL;
	self->data_size = self->hello_size = 0;
	self->own_context = NULL;
	self->state = STAYS_ALONE;
	self->moves = FALSE;
	if (self->lobbied)
		IDirectPlay8LobbiedApplication_Release(self->lobbied);
	self->lobbied = NULL;
	self->lobby = 0;
}

HRESULT make_session(role role, REFIID iid, void **out)
{
	session *const made = make_room(sizeof *made);
	HRESULT status;
	if (!made)
		return DPNERR_OUTOFMEMORY;
	if (!(made->wakes = CreateEventW(NULL, FALSE, FALSE, NULL))) {
		give_back(made);
		return DPNERR_OUTOFMEMORY;
	}
	if (role == IS_PEER)
		made->face.peer.lpVtbl = &peer_table;
	else if (role == IS_CLIENT)
		made->face.client.lpVtbl = &client_table;
	else
		made->face.server.lpVtbl = &server_table;
	made->references = 1;
	made->role = role;
	made->socket = made->asked = INVALID_SOCKET;
	made->last = &made->first;
	InitializeCriticalSection(&made->lock);
	reset(made);
	status = IDirectPlay8Peer_QueryInterface(&made->face.peer, iid, out);
	session_release(made);
	return status;
}

HRESULT session_query(session *self, const IID *own, REFIID iid, void **out)
{
	if (!out)
		return DPNERR_INVALIDPOINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, own) ? &self->face : NULL;
	if (!*out)
		return DPNERR_NOINTERFACE;
	InterlockedIncrement(&self->references);
	return DPN_OK;
}

void free_session(session *self)
{
	reset(self);
	CloseHandle(self->wakes);
	DeleteCriticalSection(&self->lock);
	give_back(self);
}
