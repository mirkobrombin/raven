/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: the interface of a client: it is joined to its server only. */
#include "session.h"

static session *of(IDirectPlay8Client *face) { return CONTAINING_RECORD(face, session, face.client); }

static HRESULT WINAPI client_query(IDirectPlay8Client *face, REFIID iid, void **out)
{
	return session_query(of(face), &IID_IDirectPlay8Client, iid, out);
}

static ULONG WINAPI client_reference(IDirectPlay8Client *face) { return InterlockedIncrement(&of(face)->references); }
static ULONG WINAPI client_release(IDirectPlay8Client *face) { return session_release(of(face)); }

static HRESULT WINAPI client_initialize(IDirectPlay8Client *face, void *user, PFNDPNMESSAGEHANDLER handler, DWORD flags)
{
	return session_initialize(of(face), user, handler, flags);
}

static HRESULT WINAPI client_providers(IDirectPlay8Client *face, const GUID *provider, const GUID *application, DPN_SERVICE_PROVIDER_INFO *out,
	DWORD *size, DWORD *count, DWORD flags)
{
	(void)application;
	return session_providers(of(face), provider, out, size, count, flags);
}

static HRESULT WINAPI client_enumerate(IDirectPlay8Client *face, DPN_APPLICATION_DESC *about, IDirectPlay8Address *host, IDirectPlay8Address
	*device, void *data, DWORD size, DWORD count, DWORD pause, DWORD patience, void *context, DPNHANDLE *handle, DWORD flags)
{
	return session_enumerate(of(face), about, host, device, data, size, count, pause, patience, context, handle, flags);
}

static HRESULT WINAPI client_cancel(IDirectPlay8Client *face, DPNHANDLE handle, DWORD flags)
{
	return session_cancel(of(face), handle, flags);
}

static HRESULT WINAPI client_connect_up(IDirectPlay8Client *face, const DPN_APPLICATION_DESC *about, IDirectPlay8Address *host, IDirectPlay8Address
	*device, const DPN_SECURITY_DESC *security, const DPN_SECURITY_CREDENTIALS *credentials, const void *data, DWORD size, void *context, DPNHANDLE
	*handle, DWORD flags)
{
	(void)security, (void)credentials;
	return session_connect(of(face), about, host, device, data, size, NULL, context, handle, flags);
}

static HRESULT WINAPI client_send_up(IDirectPlay8Client *face, const DPN_BUFFER_DESC *buffers, DWORD count, DWORD patience, void *context,
	DPNHANDLE *handle, DWORD flags)
{
	return session_send(of(face), 0, buffers, count, patience, context, handle, flags);
}

static HRESULT WINAPI client_queue_up(IDirectPlay8Client *face, DWORD *messages, DWORD *bytes, DWORD flags)
{
	return session_queue(of(face), 0, messages, bytes, flags);
}

static HRESULT WINAPI client_get_description(IDirectPlay8Client *face, DPN_APPLICATION_DESC *out, DWORD *size, DWORD flags)
{
	(void)flags;
	return session_get_description(of(face), out, size);
}

static HRESULT WINAPI client_set_info(IDirectPlay8Client *face, const DPN_PLAYER_INFO *info, void *context, DPNHANDLE *handle, DWORD flags)
{
	return session_set_info(of(face), info, context, handle, flags);
}

static HRESULT WINAPI client_get_info_up(IDirectPlay8Client *face, DPN_PLAYER_INFO *out, DWORD *size, DWORD flags)
{
	(void)flags;
	return session_get_info(of(face), 0, out, size);
}

static HRESULT WINAPI client_address_up(IDirectPlay8Client *face, IDirectPlay8Address **out, DWORD flags)
{
	(void)flags;
	return session_address(of(face), 0, out);
}

static HRESULT WINAPI client_close(IDirectPlay8Client *face, DWORD flags)
{
	return session_close(of(face), flags);
}

static HRESULT WINAPI client_give(IDirectPlay8Client *face, DPNHANDLE handle, DWORD flags)
{
	(void)flags;
	return session_return(of(face), handle);
}

static HRESULT WINAPI client_get_caps(IDirectPlay8Client *face, DPN_CAPS *out, DWORD flags)
{
	(void)flags;
	return session_get_caps(of(face), out);
}

static HRESULT WINAPI client_set_caps(IDirectPlay8Client *face, const DPN_CAPS *in, DWORD flags)
{
	(void)flags;
	return session_set_caps(of(face), in);
}

static HRESULT WINAPI client_set_provider(IDirectPlay8Client *face, const GUID *provider, const DPN_SP_CAPS *in, DWORD flags)
{
	(void)flags;
	return session_set_provider(of(face), provider, in);
}

static HRESULT WINAPI client_get_provider(IDirectPlay8Client *face, const GUID *provider, DPN_SP_CAPS *out, DWORD flags)
{
	(void)flags;
	return session_get_provider(of(face), provider, out);
}

static HRESULT WINAPI client_connection_up(IDirectPlay8Client *face, DPN_CONNECTION_INFO *out, DWORD flags)
{
	(void)flags;
	return session_connection(of(face), 0, out);
}

static HRESULT WINAPI client_lobby(IDirectPlay8Client *face, DPNHANDLE handle, IDirectPlay8LobbiedApplication *lobbied, DWORD flags)
{
	return session_lobby(of(face), handle, lobbied, flags);
}

IDirectPlay8ClientVtbl client_table = {client_query, client_reference, client_release, client_initialize, client_providers, client_enumerate,
	client_cancel, client_connect_up, client_send_up, client_queue_up, client_get_description, client_set_info, client_get_info_up, client_address_up,
	client_close, client_give, client_get_caps, client_set_caps, client_set_provider, client_get_provider, client_connection_up, client_lobby};
