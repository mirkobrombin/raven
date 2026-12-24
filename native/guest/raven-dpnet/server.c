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
