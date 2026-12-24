/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: the interface of a peer: every machine of its session is joined to every other one. */
#include "session.h"

static session *of(IDirectPlay8Peer *face) { return CONTAINING_RECORD(face, session, face.peer); }

static HRESULT WINAPI peer_query(IDirectPlay8Peer *face, REFIID iid, void **out)
{
	return session_query(of(face), &IID_IDirectPlay8Peer, iid, out);
}

static ULONG WINAPI peer_reference(IDirectPlay8Peer *face) { return InterlockedIncrement(&of(face)->references); }
static ULONG WINAPI peer_release(IDirectPlay8Peer *face) { return session_release(of(face)); }

static HRESULT WINAPI peer_initialize(IDirectPlay8Peer *face, void *user, PFNDPNMESSAGEHANDLER handler, DWORD flags)
{
	return session_initialize(of(face), user, handler, flags);
}

static HRESULT WINAPI peer_providers(IDirectPlay8Peer *face, const GUID *provider, const GUID *application, DPN_SERVICE_PROVIDER_INFO *out, DWORD
	*size, DWORD *count, DWORD flags)
{
	(void)application;
	return session_providers(of(face), provider, out, size, count, flags);
}

static HRESULT WINAPI peer_cancel(IDirectPlay8Peer *face, DPNHANDLE handle, DWORD flags)
{
	return session_cancel(of(face), handle, flags);
}

static HRESULT WINAPI peer_connect_to(IDirectPlay8Peer *face, const DPN_APPLICATION_DESC *about, IDirectPlay8Address *host, IDirectPlay8Address
	*device, const DPN_SECURITY_DESC *security, const DPN_SECURITY_CREDENTIALS *credentials, const void *data, DWORD size, void *own_context, void
	*context, DPNHANDLE *handle, DWORD flags)
{
	(void)security, (void)credentials;
	return session_connect(of(face), about, host, device, data, size, own_context, context, handle, flags);
}

static HRESULT WINAPI peer_send_to(IDirectPlay8Peer *face, DPNID to, const DPN_BUFFER_DESC *buffers, DWORD count, DWORD patience, void *context,
	DPNHANDLE *handle, DWORD flags)
{
	return session_send(of(face), to, buffers, count, patience, context, handle, flags);
}

static HRESULT WINAPI peer_queue_to(IDirectPlay8Peer *face, DPNID to, DWORD *messages, DWORD *bytes, DWORD flags)
{
	return session_queue(of(face), to, messages, bytes, flags);
}

static HRESULT WINAPI peer_host(IDirectPlay8Peer *face, const DPN_APPLICATION_DESC *about, IDirectPlay8Address **devices, DWORD count, const
	DPN_SECURITY_DESC *security, const DPN_SECURITY_CREDENTIALS *credentials, void *own_context, DWORD flags)
{
	(void)security, (void)credentials;
	return session_host(of(face), about, devices, count, own_context, flags);
}

static HRESULT WINAPI peer_get_description(IDirectPlay8Peer *face, DPN_APPLICATION_DESC *out, DWORD *size, DWORD flags)
{
	(void)flags;
	return session_get_description(of(face), out, size);
}

static HRESULT WINAPI peer_set_description(IDirectPlay8Peer *face, const DPN_APPLICATION_DESC *about, DWORD flags)
{
	(void)flags;
	return session_set_description(of(face), about);
}

static HRESULT WINAPI peer_new_group(IDirectPlay8Peer *face, const DPN_GROUP_INFO *info, void *group_context, void *context, DPNHANDLE *handle,
	DWORD flags)
{
	return session_new_group(of(face), info, group_context, context, handle, flags);
}

static HRESULT WINAPI peer_end_group(IDirectPlay8Peer *face, DPNID group, void *context, DPNHANDLE *handle, DWORD flags)
{
	return session_change_group(of(face), GROUP_LEFT, group, 0, context, handle, flags);
}

static HRESULT WINAPI peer_join_group(IDirectPlay8Peer *face, DPNID group, DPNID player, void *context, DPNHANDLE *handle, DWORD flags)
{
	return session_change_group(of(face), PLAYER_IN_GROUP, group, player, context, handle, flags);
}

static HRESULT WINAPI peer_leave_group(IDirectPlay8Peer *face, DPNID group, DPNID player, void *context, DPNHANDLE *handle, DWORD flags)
{
	return session_change_group(of(face), PLAYER_OUT_OF_GROUP, group, player, context, handle, flags);
}

static HRESULT WINAPI peer_set_group(IDirectPlay8Peer *face, DPNID group, DPN_GROUP_INFO *info, void *context, DPNHANDLE *handle, DWORD flags)
{
	return session_set_group(of(face), group, info, context, handle, flags);
}

static HRESULT WINAPI peer_get_group(IDirectPlay8Peer *face, DPNID group, DPN_GROUP_INFO *out, DWORD *size, DWORD flags)
{
	(void)flags;
	return session_get_group(of(face), group, out, size);
}

static HRESULT WINAPI peer_list(IDirectPlay8Peer *face, DPNID *out, DWORD *count, DWORD flags)
{
	return session_list(of(face), out, count, flags);
}

static HRESULT WINAPI peer_members(IDirectPlay8Peer *face, DPNID group, DPNID *out, DWORD *count, DWORD flags)
{
	(void)flags;
	return session_members(of(face), group, out, count);
}

static HRESULT WINAPI peer_set_info(IDirectPlay8Peer *face, const DPN_PLAYER_INFO *info, void *context, DPNHANDLE *handle, DWORD flags)
{
	return session_set_info(of(face), info, context, handle, flags);
}

static HRESULT WINAPI peer_get_info_of(IDirectPlay8Peer *face, DPNID id, DPN_PLAYER_INFO *out, DWORD *size, DWORD flags)
{
	(void)flags;
	return session_get_info(of(face), id, out, size);
}

static HRESULT WINAPI peer_address_of_one(IDirectPlay8Peer *face, DPNID id, IDirectPlay8Address **out, DWORD flags)
{
	(void)flags;
	return session_address(of(face), id, out);
}

static HRESULT WINAPI peer_addresses(IDirectPlay8Peer *face, IDirectPlay8Address **out, DWORD *count, DWORD flags)
{
	(void)flags;
	return session_addresses(of(face), out, count);
}

static HRESULT WINAPI peer_close(IDirectPlay8Peer *face, DWORD flags)
{
	return session_close(of(face), flags);
}

static HRESULT WINAPI peer_enumerate(IDirectPlay8Peer *face, DPN_APPLICATION_DESC *about, IDirectPlay8Address *host, IDirectPlay8Address *device,
	void *data, DWORD size, DWORD count, DWORD pause, DWORD patience, void *context, DPNHANDLE *handle, DWORD flags)
{
	return session_enumerate(of(face), about, host, device, data, size, count, pause, patience, context, handle, flags);
}

static HRESULT WINAPI peer_expel(IDirectPlay8Peer *face, DPNID id, const void *data, DWORD size, DWORD flags)
{
	(void)flags;
	return session_expel(of(face), id, data, size);
}

static HRESULT WINAPI peer_give(IDirectPlay8Peer *face, DPNHANDLE handle, DWORD flags)
{
	(void)flags;
	return session_return(of(face), handle);
}

static HRESULT WINAPI peer_player_context(IDirectPlay8Peer *face, DPNID id, void **out, DWORD flags)
{
	(void)flags;
	return session_context(of(face), id, FALSE, out);
}

static HRESULT WINAPI peer_group_context(IDirectPlay8Peer *face, DPNID id, void **out, DWORD flags)
{
	(void)flags;
	return session_context(of(face), id, TRUE, out);
}

static HRESULT WINAPI peer_get_caps(IDirectPlay8Peer *face, DPN_CAPS *out, DWORD flags)
{
	(void)flags;
	return session_get_caps(of(face), out);
}

static HRESULT WINAPI peer_set_caps(IDirectPlay8Peer *face, const DPN_CAPS *in, DWORD flags)
{
	(void)flags;
	return session_set_caps(of(face), in);
}

static HRESULT WINAPI peer_set_provider(IDirectPlay8Peer *face, const GUID *provider, const DPN_SP_CAPS *in, DWORD flags)
{
	(void)flags;
	return session_set_provider(of(face), provider, in);
}

static HRESULT WINAPI peer_get_provider(IDirectPlay8Peer *face, const GUID *provider, DPN_SP_CAPS *out, DWORD flags)
{
	(void)flags;
	return session_get_provider(of(face), provider, out);
}

static HRESULT WINAPI peer_connection_of(IDirectPlay8Peer *face, DPNID id, DPN_CONNECTION_INFO *out, DWORD flags)
{
	(void)flags;
	return session_connection(of(face), id, out);
}

static HRESULT WINAPI peer_lobby(IDirectPlay8Peer *face, DPNHANDLE handle, IDirectPlay8LobbiedApplication *lobbied, DWORD flags)
{
	return session_lobby(of(face), handle, lobbied, flags);
}

static HRESULT WINAPI peer_terminate(IDirectPlay8Peer *face, void *data, DWORD size, DWORD flags)
{
	(void)flags;
	return session_terminate(of(face), data, size);
}

IDirectPlay8PeerVtbl peer_table = {peer_query, peer_reference, peer_release, peer_initialize, peer_providers, peer_cancel, peer_connect_to,
	peer_send_to, peer_queue_to, peer_host, peer_get_description, peer_set_description, peer_new_group, peer_end_group, peer_join_group,
	peer_leave_group, peer_set_group, peer_get_group, peer_list, peer_members, peer_set_info, peer_get_info_of, peer_address_of_one, peer_addresses,
	peer_close, peer_enumerate, peer_expel, peer_give, peer_player_context, peer_group_context, peer_get_caps, peer_set_caps, peer_set_provider,
	peer_get_provider, peer_connection_of, peer_lobby, peer_terminate};
