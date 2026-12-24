/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: the interface of a server: its clients know nothing of each other. */
#include "session.h"

static session *of(IDirectPlay8Server *face) { return CONTAINING_RECORD(face, session, face.server); }

static HRESULT WINAPI server_query(IDirectPlay8Server *face, REFIID iid, void **out)
{
	return session_query(of(face), &IID_IDirectPlay8Server, iid, out);
}

static ULONG WINAPI server_reference(IDirectPlay8Server *face) { return InterlockedIncrement(&of(face)->references); }
static ULONG WINAPI server_release(IDirectPlay8Server *face) { return session_release(of(face)); }

static HRESULT WINAPI server_initialize(IDirectPlay8Server *face, void *user, PFNDPNMESSAGEHANDLER handler, DWORD flags)
{
	return session_initialize(of(face), user, handler, flags);
}

static HRESULT WINAPI server_providers(IDirectPlay8Server *face, const GUID *provider, const GUID *application, DPN_SERVICE_PROVIDER_INFO *out,
	DWORD *size, DWORD *count, DWORD flags)
{
	(void)application;
	return session_providers(of(face), provider, out, size, count, flags);
}

static HRESULT WINAPI server_cancel(IDirectPlay8Server *face, DPNHANDLE handle, DWORD flags)
{
	return session_cancel(of(face), handle, flags);
}

static HRESULT WINAPI server_queue_to(IDirectPlay8Server *face, DPNID to, DWORD *messages, DWORD *bytes, DWORD flags)
{
	return session_queue(of(face), to, messages, bytes, flags);
}

static HRESULT WINAPI server_get_description(IDirectPlay8Server *face, DPN_APPLICATION_DESC *out, DWORD *size, DWORD flags)
{
	(void)flags;
	return session_get_description(of(face), out, size);
}

static HRESULT WINAPI server_set_info(IDirectPlay8Server *face, const DPN_PLAYER_INFO *info, void *context, DPNHANDLE *handle, DWORD flags)
{
	return session_set_info(of(face), info, context, handle, flags);
}

static HRESULT WINAPI server_get_info_of(IDirectPlay8Server *face, DPNID id, DPN_PLAYER_INFO *out, DWORD *size, DWORD flags)
{
	(void)flags;
	return session_get_info(of(face), id, out, size);
}

static HRESULT WINAPI server_address_of_one(IDirectPlay8Server *face, DPNID id, IDirectPlay8Address **out, DWORD flags)
{
	(void)flags;
	return session_address(of(face), id, out);
}

static HRESULT WINAPI server_addresses(IDirectPlay8Server *face, IDirectPlay8Address **out, DWORD *count, DWORD flags)
{
	(void)flags;
	return session_addresses(of(face), out, count);
}

static HRESULT WINAPI server_set_description(IDirectPlay8Server *face, const DPN_APPLICATION_DESC *about, DWORD flags)
{
	(void)flags;
	return session_set_description(of(face), about);
}

static HRESULT WINAPI server_host(IDirectPlay8Server *face, const DPN_APPLICATION_DESC *about, IDirectPlay8Address **devices, DWORD count, const
	DPN_SECURITY_DESC *security, const DPN_SECURITY_CREDENTIALS *credentials, void *own_context, DWORD flags)
{
	(void)security, (void)credentials;
	return session_host(of(face), about, devices, count, own_context, flags);
}

static HRESULT WINAPI server_send_to(IDirectPlay8Server *face, DPNID to, const DPN_BUFFER_DESC *buffers, DWORD count, DWORD patience, void
	*context, DPNHANDLE *handle, DWORD flags)
{
	return session_send(of(face), to, buffers, count, patience, context, handle, flags);
}

static HRESULT WINAPI server_new_group(IDirectPlay8Server *face, const DPN_GROUP_INFO *info, void *group_context, void *context, DPNHANDLE *handle,
	DWORD flags)
{
	return session_new_group(of(face), info, group_context, context, handle, flags);
}

static HRESULT WINAPI server_end_group(IDirectPlay8Server *face, DPNID group, void *context, DPNHANDLE *handle, DWORD flags)
{
	return session_change_group(of(face), GROUP_LEFT, group, 0, context, handle, flags);
}

static HRESULT WINAPI server_join_group(IDirectPlay8Server *face, DPNID group, DPNID player, void *context, DPNHANDLE *handle, DWORD flags)
{
	return session_change_group(of(face), PLAYER_IN_GROUP, group, player, context, handle, flags);
}

static HRESULT WINAPI server_leave_group(IDirectPlay8Server *face, DPNID group, DPNID player, void *context, DPNHANDLE *handle, DWORD flags)
{
	return session_change_group(of(face), PLAYER_OUT_OF_GROUP, group, player, context, handle, flags);
}

static HRESULT WINAPI server_set_group(IDirectPlay8Server *face, DPNID group, DPN_GROUP_INFO *info, void *context, DPNHANDLE *handle, DWORD flags)
{
	return session_set_group(of(face), group, info, context, handle, flags);
}

static HRESULT WINAPI server_get_group(IDirectPlay8Server *face, DPNID group, DPN_GROUP_INFO *out, DWORD *size, DWORD flags)
{
	(void)flags;
	return session_get_group(of(face), group, out, size);
}

static HRESULT WINAPI server_list(IDirectPlay8Server *face, DPNID *out, DWORD *count, DWORD flags)
{
	return session_list(of(face), out, count, flags);
}

static HRESULT WINAPI server_members(IDirectPlay8Server *face, DPNID group, DPNID *out, DWORD *count, DWORD flags)
{
	(void)flags;
	return session_members(of(face), group, out, count);
}

static HRESULT WINAPI server_close(IDirectPlay8Server *face, DWORD flags)
{
	return session_close(of(face), flags);
}

static HRESULT WINAPI server_expel(IDirectPlay8Server *face, DPNID id, const void *data, DWORD size, DWORD flags)
{
	(void)flags;
	return session_expel(of(face), id, data, size);
}

static HRESULT WINAPI server_give(IDirectPlay8Server *face, DPNHANDLE handle, DWORD flags)
{
	(void)flags;
	return session_return(of(face), handle);
}

static HRESULT WINAPI server_player_context(IDirectPlay8Server *face, DPNID id, void **out, DWORD flags)
{
	(void)flags;
	return session_context(of(face), id, FALSE, out);
}

static HRESULT WINAPI server_group_context(IDirectPlay8Server *face, DPNID id, void **out, DWORD flags)
{
	(void)flags;
	return session_context(of(face), id, TRUE, out);
}

static HRESULT WINAPI server_get_caps(IDirectPlay8Server *face, DPN_CAPS *out, DWORD flags)
{
	(void)flags;
	return session_get_caps(of(face), out);
}

static HRESULT WINAPI server_set_caps(IDirectPlay8Server *face, const DPN_CAPS *in, DWORD flags)
{
	(void)flags;
	return session_set_caps(of(face), in);
}

static HRESULT WINAPI server_set_provider(IDirectPlay8Server *face, const GUID *provider, const DPN_SP_CAPS *in, DWORD flags)
{
	(void)flags;
	return session_set_provider(of(face), provider, in);
}

static HRESULT WINAPI server_get_provider(IDirectPlay8Server *face, const GUID *provider, DPN_SP_CAPS *out, DWORD flags)
{
	(void)flags;
	return session_get_provider(of(face), provider, out);
}

static HRESULT WINAPI server_connection_of(IDirectPlay8Server *face, DPNID id, DPN_CONNECTION_INFO *out, DWORD flags)
{
	(void)flags;
	return session_connection(of(face), id, out);
}

static HRESULT WINAPI server_lobby(IDirectPlay8Server *face, DPNHANDLE handle, IDirectPlay8LobbiedApplication *lobbied, DWORD flags)
{
	return session_lobby(of(face), handle, lobbied, flags);
}

IDirectPlay8ServerVtbl server_table = {server_query, server_reference, server_release, server_initialize, server_providers, server_cancel,
	server_queue_to, server_get_description, server_set_info, server_get_info_of, server_address_of_one, server_addresses, server_set_description,
	server_host, server_send_to, server_new_group, server_end_group, server_join_group, server_leave_group, server_set_group, server_get_group,
	server_list, server_members, server_close, server_expel, server_give, server_player_context, server_group_context, server_get_caps,
	server_set_caps, server_set_provider, server_get_provider, server_connection_of, server_lobby};
