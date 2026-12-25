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

ULONG session_release(session *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	session_close(self, 0);
	if (self->telling_thread == GetCurrentThreadId())
		self->dies = TRUE;
	else
		free_session(self);
	return 0;
}

HRESULT session_initialize(session *self, void *user, PFNDPNMESSAGEHANDLER handler, DWORD flags)
{
	HRESULT status = DPN_OK;
	(void)flags;
	if (!handler)
		return DPNERR_INVALIDPARAM;
	EnterCriticalSection(&self->lock);
	if (self->handler)
		return leave(self, DPNERR_ALREADYINITIALIZED);
	self->user = user;
	self->handler = handler;
	if (!start_telling(self)) {
		self->handler = NULL;
		status = DPNERR_OUTOFMEMORY;
	}
	return leave(self, status);
}

/* ---- the end ---- */

static void end_all(session *self, HRESULT why)
{
	if (self->joins)
		join_failed(self, why, NULL, 0);
	while (self->searches)
		end_search(self, self->searches, why);
}

/* The program hears that everybody is gone, and the others that this machine is. */
static void leave_session(session *self, BOOL at_once)
{
	const BOOL was_in = self->state == PLAYS || self->state == HOSTS;
	entry *one;
	line *each;
	self->state = LEAVES;
	for (one = was_in ? self->entries : NULL; one; one = one->next)
		if (one->flags & ENTRY_GROUP)
			tell_group_gone(self, one, DPNDESTROYGROUPREASON_NORMAL);
		else
			tell_player_gone(self, one, DPNDESTROYPLAYERREASON_NORMAL);
	clear_table(self);
	for (each = self->lines; each; each = each->next)
		if (at_once)
			cut_line(each);
		else
			end_line(each);
	SetEvent(self->wakes);
}

HRESULT session_close(session *self, DWORD flags)
{
	const DWORD began = GetTickCount();
	operation *one;
	BOOL busy = TRUE;
	EnterCriticalSection(&self->lock);
	if (!self->handler || self->closing)
		return leave(self, DPNERR_UNINITIALIZED);
	self->closing = TRUE;
	end_all(self, DPNERR_USERCANCEL);
	leave_session(self, (flags & DPNCLOSE_IMMEDIATE) != 0);
	LeaveCriticalSection(&self->lock);
	/* Everything that was sent arrives before the lines end. */
	while (busy) {
		EnterCriticalSection(&self->lock);
		busy = self->lines && GetTickCount() - began < 10000;
		LeaveCriticalSection(&self->lock);
		if (busy)
			Sleep(5);
	}
	close_wire(self);
	EnterCriticalSection(&self->lock);
	break_promises(self, NULL, DPNERR_USERCANCEL);
	for (one = self->operations; one;) {
		operation *const next = one->next;
		if (one->kind == DOES_CHANGE)
			end_operation(self, one, DPNERR_USERCANCEL);
		one = next;
	}
	LeaveCriticalSection(&self->lock);
	stop_telling(self);
	EnterCriticalSection(&self->lock);
	drop_parcels(self);
	reset(self);
	self->handler = NULL;
	self->closing = FALSE;
	return leave(self, DPN_OK);
}

/* ---- providers and devices ---- */

typedef struct {
	BYTE *out;
	DWORD room, strings, count, whole, size;
} listing;

static void list_one(listing *self, const GUID *identity, const WCHAR *name)
{
	DPN_SERVICE_PROVIDER_INFO *const at = (DPN_SERVICE_PROVIDER_INFO *)self->out + self->count;
	const DWORD size = text_size(name);
	if (self->out) {
		*at = (DPN_SERVICE_PROVIDER_INFO){.guid = *identity, .pwszName = (WCHAR *)(self->out + self->strings)};
		memcpy(self->out + self->strings, name, size);
	}
	self->strings += size;
	self->size += sizeof *at + size;
	++self->count;
}

static void list_devices(listing *self)
{
	IP_ADAPTER_INFO *all, *one;
	ULONG size = 0;
	GetAdaptersInfo(NULL, &size);
	if (!(all = size ? make_room(size) : NULL))
		return;
	if (GetAdaptersInfo(all, &size) == ERROR_SUCCESS)
		for (one = all; one; one = one->Next) {
			WCHAR identity[64], name[sizeof one->Description + 8];
			GUID device;
			if (one->Type == MIB_IF_TYPE_LOOPBACK || !MultiByteToWideChar(CP_ACP, 0, one->AdapterName, -1, identity, 64) ||
				FAILED(CLSIDFromString(identity, &device)) || !MultiByteToWideChar(CP_ACP, 0, one->Description, -1, name, sizeof name / sizeof *name))
				continue;
			list_one(self, &device, name);
		}
	give_back(all);
}

static void list(listing *self, const GUID *provider)
{
	if (provider)
		list_devices(self);
	else
		list_one(self, &CLSID_DP8SP_TCPIP, L"DirectPlay8 TCP/IP Service Provider");
}

HRESULT session_providers(session *self, const GUID *provider, DPN_SERVICE_PROVIDER_INFO *out, DWORD *size, DWORD *count, DWORD flags)
{
	listing measured = {0}, made = {0};
	(void)flags;
	if (!size || !count || (*size && !out))
		return DPNERR_INVALIDPOINTER;
	if (!self->handler)
		return DPNERR_UNINITIALIZED;
	if (provider && !same(provider, &CLSID_DP8SP_TCPIP))
		return DPNERR_DOESNOTEXIST;
	list(&measured, provider);
	*count = measured.count;
	if (*size < measured.size) {
		*size = measured.size;
		return DPNERR_BUFFERTOOSMALL;
	}
	*size = measured.size;
	made.out = (BYTE *)out;
	made.strings = measured.count * sizeof *out;
	if (measured.count)
		list(&made, provider);
	return DPN_OK;
}

/* ---- looking for sessions ---- */

static HRESULT port_of(IDirectPlay8Address *device, WORD *port)
{
	SOCKADDR_IN here;
	BOOL host, own;
	const HRESULT status = read_address(device, &here, &host, &own);
	*port = SUCCEEDED(status) && own ? ntohs(here.sin_port) : 0;
	return FAILED(status) ? DPNERR_INVALIDDEVICEADDRESS : DPN_OK;
}

HRESULT session_enumerate(session *self, const DPN_APPLICATION_DESC *about, IDirectPlay8Address *host, IDirectPlay8Address *device, const void *data,
	DWORD size, DWORD count, DWORD pause, DWORD patience, void *context, DPNHANDLE *handle, DWORD flags)
{
	const BOOL waits = (flags & DPNENUMHOSTS_SYNC) != 0;
	SOCKADDR_IN there;
	BOOL has_host, has_port;
	operation *what;
	HRESULT status;
	search *made;
	WORD port;
	if ((!waits && !handle) || (size && !data))
		return DPNERR_INVALIDPOINTER;
	if (size > self->provider.dwMaxEnumPayloadSize)
		return DPNERR_ENUMQUERYTOOLARGE;
	if (FAILED(status = read_address(host, &there, &has_host, &has_port)) || FAILED(status = port_of(device, &port)))
		return status;
	if (!has_host)
		there.sin_addr.s_addr = INADDR_BROADCAST;
	if (!has_port)
		there.sin_port = htons(DPNA_DPNSVR_PORT);
	EnterCriticalSection(&self->lock);
	if (!self->handler || self->closing)
		return leave(self, DPNERR_UNINITIALIZED);
	if (FAILED(status = open_wire(self, port, FALSE)))
		return leave(self, status);
	if (!(made = make_room(sizeof *made)) || (size && !(made->data = copy_bytes(data, size))) || !(what = new_operation(self, DOES_ENUMERATE, context, waits))) {
		if (made)
			give_back(made->data);
		give_back(made);
		return leave(self, DPNERR_OUTOFMEMORY);
	}
	made->what = what;
	made->application = about ? about->guidApplication : GUID_NULL;
	made->size = size;
	made->forever = count == INFINITE;
	made->left = count ? count : self->provider.dwDefaultEnumCount;
	made->pause = pause ? pause : self->provider.dwDefaultEnumRetryInterval;
	made->endless = patience == INFINITE;
	made->patience = patience ? patience : self->provider.dwDefaultEnumTimeout;
	made->due = GetTickCount();
	made->number = ++self->last_search << 4;
	made->there = there;
	made->context = context;
	made->next = self->searches;
	self->searches = made;
	if (handle)
		*handle = waits ? 0 : what->handle;
	SetEvent(self->wakes);
	return leave_operation(self, waits ? what : NULL);
}

/* ---- joining and hosting ---- */

static HRESULT can_begin(const session *self)
{
	if (!self->handler || self->closing)
		return DPNERR_UNINITIALIZED;
	return self->state == HOSTS ? DPNERR_HOSTING : self->state == JOINS ? DPNERR_CONNECTING : self->state != STAYS_ALONE ? DPNERR_ALREADYCONNECTED : DPN_OK;
}

HRESULT session_connect(session *self, const DPN_APPLICATION_DESC *about, IDirectPlay8Address *host, IDirectPlay8Address *device, const void *data,
	DWORD size, void *own_context, void *context, DPNHANDLE *handle, DWORD flags)
{
	const BOOL waits = (flags & DPNCONNECT_SYNC) != 0;
	SOCKADDR_IN there;
	BOOL has_host, has_port;
	operation *what;
	HRESULT status;
	WORD port;
	if (!about || !host || (!waits && !handle) || (size && !data))
		return DPNERR_INVALIDPOINTER;
	if (about->dwSize != sizeof *about)
		return DPNERR_INVALIDPARAM;
	if (FAILED(status = read_address(host, &there, &has_host, &has_port)) || FAILED(status = port_of(device, &port)))
		return status;
	if (!has_host)
		return DPNERR_INVALIDHOSTADDRESS;
	if (!has_port)
		there.sin_port = htons(DPNA_DPNSVR_PORT);
	EnterCriticalSection(&self->lock);
	if (FAILED(status = can_begin(self)) || FAILED(status = open_wire(self, port, FALSE)))
		return leave(self, status);
	drop_description(&self->wanted);
	drop_description(&self->about);
	give_back(self->hello);
	self->hello = copy_bytes(data, size);
	self->hello_size = self->hello ? size : 0;
	self->own_context = own_context;
	/* What the host announced says whether messages are signed. */
	self->about.dwFlags = about->dwFlags;
	if ((size && !self->hello) || FAILED(copy_description(&self->wanted, about)) || !(what = new_operation(self, DOES_CONNECT, context, waits)))
		return leave(self, DPNERR_OUTOFMEMORY);
	if (about->pwszPassword && !self->wanted.pwszPassword)
		self->wanted.pwszPassword = copy_text(about->pwszPassword);
	if (handle)
		*handle = waits ? 0 : what->handle;
	self->joins = what;
	self->state = JOINS;
	if (!(self->joins_by = new_link(self, &there, TO_HOST, 0)))
		join_failed(self, DPNERR_OUTOFMEMORY, NULL, 0);
	return leave_operation(self, waits ? what : NULL);
}

HRESULT session_host(session *self, const DPN_APPLICATION_DESC *about, IDirectPlay8Address **devices, DWORD count, void *own_context, DWORD flags)
{
	const DWORD signs = DPNSESSION_FAST_SIGNED | DPNSESSION_FULL_SIGNED;
	ULONGLONG identity[2] = {random_secret(), random_secret()};
	HRESULT status;
	WORD port = 0;
	entry *own;
	(void)flags;
	if (!about || (count && !devices))
		return DPNERR_INVALIDPOINTER;
	if (about->dwSize != sizeof *about || same(&about->guidApplication, &GUID_NULL))
		return DPNERR_INVALIDPARAM;
	if ((about->dwFlags & signs) == signs || !(about->dwFlags & DPNSESSION_CLIENT_SERVER) != (self->role == IS_PEER) ||
		(self->role != IS_PEER && about->dwFlags & DPNSESSION_MIGRATE_HOST))
		return DPNERR_INVALIDFLAGS;
	if (about->dwFlags & DPNSESSION_REQUIREPASSWORD && !about->pwszPassword)
		return DPNERR_INVALIDPARAM;
	if (count && FAILED(status = port_of(devices[0], &port)))
		return status;
	EnterCriticalSection(&self->lock);
	if (FAILED(status = can_begin(self)) || FAILED(status = open_wire(self, port, TRUE)))
		return leave(self, status);
	drop_description(&self->about);
	if (FAILED(status = copy_description(&self->about, about)))
		return leave(self, status);
	memcpy(&self->about.guidInstance, identity, sizeof(GUID));
	self->version = self->settled = 1;
	if (!(own = add_entry(self, next_id(self), ENTRY_LOCAL | ENTRY_HOST | ENTRY_AVAILABLE | (self->role == IS_PEER ? ENTRY_PEER : ENTRY_SERVER))))
		return leave(self, DPNERR_OUTOFMEMORY);
	own->version = 1;
	own->net_version = NET_VERSION;
	own->context = own_context;
	set_entry(own, DPNINFO_NAME | DPNINFO_DATA, self->name, self->data, self->data_size);
	self->own = self->host = own;
	self->state = HOSTS;
	tell_player(self, own);
	listen_for_queries(self);
	return leave(self, DPN_OK);
}

/* ---- taking back ---- */

static BOOL take_back_sends(session *self, const operation *what, const line *to, DWORD priorities)
{
	BOOL found = FALSE;
	line *one;
	int index;
	for (one = self->lines; one; one = one->next)
		for (index = 0; index < PRIORITIES && (!to || one == to); ++index) {
			sending *each = priorities >> index & 1 ? one->waiting[index] : NULL;
			while (each) {
				sending *const next = each->next;
				if (each->kind != SENT_CORE && (!what || each->context == what))
					found |= take_back(one, each, DPNERR_USERCANCEL);
				each = next;
			}
		}
	return found;
}

static void stop_joining(session *self)
{
	line *one;
	join_failed(self, DPNERR_USERCANCEL, NULL, 0);
	for (one = self->lines; one; one = one->next)
		cut_line(one);
	SetEvent(self->wakes);
}

static HRESULT cancel_one(session *self, DPNHANDLE handle)
{
	operation *const what = operation_of(self, handle);
	search *one;
	if (!what)
		return DPNERR_INVALIDHANDLE;
	switch (what->kind) {
	case DOES_ENUMERATE:
		for (one = self->searches; one && one->what != what; one = one->next)
			;
		if (one)
			end_search(self, one, DPNERR_USERCANCEL);
		return DPN_OK;
	case DOES_CONNECT:
		stop_joining(self);
		return DPN_OK;
	case DOES_SEND: return take_back_sends(self, what, NULL, 7) ? DPN_OK : DPNERR_CANNOTCANCEL;
	default: return DPNERR_CANNOTCANCEL;
	}
}

HRESULT session_cancel(session *self, DPNHANDLE handle, DWORD flags)
{
	const entry *to;
	DWORD priorities;
	EnterCriticalSection(&self->lock);
	if (!self->handler)
		return leave(self, DPNERR_UNINITIALIZED);
	if (flags & DPNCANCEL_PLAYER_SENDS) {
		priorities = flags & 0x70000 ? (flags >> 16 & 7) : 7;
		if (!(to = player_of(self, handle)))
			return leave(self, DPNERR_INVALIDPLAYER);
		if (to->line)
			take_back_sends(self, NULL, to->line, priorities);
		return leave(self, DPN_OK);
	}
	if (!flags)
		return leave(self, cancel_one(self, handle));
	if (flags & (DPNCANCEL_ENUM | DPNCANCEL_ALL_OPERATIONS))
		while (self->searches)
			end_search(self, self->searches, DPNERR_USERCANCEL);
	if (flags & (DPNCANCEL_CONNECT | DPNCANCEL_ALL_OPERATIONS) && self->joins)
		stop_joining(self);
	if (flags & (DPNCANCEL_SEND | DPNCANCEL_ALL_OPERATIONS))
		take_back_sends(self, NULL, NULL, 7);
	return leave(self, DPN_OK);
}

HRESULT session_queue(session *self, DPNID to, DWORD *messages, DWORD *bytes, DWORD flags)
{
	/* The bits of the priorities, in the order that the lines have them. */
	const DWORD asked = (flags & DPNGETSENDQUEUEINFO_PRIORITY_HIGH ? 1 : 0) | (flags & DPNGETSENDQUEUEINFO_PRIORITY_NORMAL ? 2 : 0) |
		(flags & DPNGETSENDQUEUEINFO_PRIORITY_LOW ? 4 : 0);
	DWORD count = 0, size = 0;
	const entry *one;
	if (!messages && !bytes)
		return DPNERR_INVALIDPARAM;
	EnterCriticalSection(&self->lock);
	one = self->role == IS_CLIENT ? self->host : player_of(self, to);
	if (!one)
		return leave(self, self->own ? DPNERR_INVALIDPLAYER : DPNERR_NOCONNECTION);
	if (one->line)
		count_waiting(one->line, asked ? asked : 7, &count, &size);
	if (messages)
		*messages = count;
	if (bytes)
		*bytes = size;
	return leave(self, DPN_OK);
}

/* ---- the session itself ---- */

HRESULT session_get_description(session *self, DPN_APPLICATION_DESC *out, DWORD *size)
{
	const DPN_APPLICATION_DESC *const from = &self->about;
	DWORD needed, names, passwords;
	BYTE *at = (BYTE *)(out + 1);
	if (!size || (*size && !out))
		return DPNERR_INVALIDPOINTER;
	EnterCriticalSection(&self->lock);
	if (!self->own)
		return leave(self, self->handler ? DPNERR_NOCONNECTION : DPNERR_UNINITIALIZED);
	names = text_size(from->pwszSessionName);
	passwords = text_size(from->pwszPassword);
	needed = sizeof *out + names + passwords + from->dwApplicationReservedDataSize;
	if (*size < needed) {
		*size = needed;
		return leave(self, DPNERR_BUFFERTOOSMALL);
	}
	*size = needed;
	*out = *from;
	out->dwSize = sizeof *out;
	if (self->host == self->own || self->role == IS_PEER)
		out->dwCurrentPlayers = count_players(self);
	out->pwszSessionName = names ? memcpy(at, from->pwszSessionName, names) : NULL;
	out->pwszPassword = passwords ? memcpy(at + names, from->pwszPassword, passwords) : NULL;
	out->pvApplicationReservedData = from->dwApplicationReservedDataSize ?
		memcpy(at + names + passwords, from->pvApplicationReservedData, from->dwApplicationReservedDataSize) : NULL;
	return leave(self, DPN_OK);
}

/* Only how many may come, the name, the password and the data of the application may change. */
HRESULT session_set_description(session *self, const DPN_APPLICATION_DESC *about)
{
	const DWORD fixed = ~(DWORD)DPNSESSION_REQUIREPASSWORD;
	DPN_APPLICATION_DESC changed;
	DWORD holes[3];
	HRESULT status;
	letter made;
	if (!about)
		return DPNERR_INVALIDPOINTER;
	EnterCriticalSection(&self->lock);
	if (!is_hosting(self))
		return leave(self, self->own ? DPNERR_NOTHOST : DPNERR_NOTREADY);
	if (about->dwMaxPlayers && about->dwMaxPlayers < count_players(self))
		return leave(self, DPNERR_INVALIDPARAM);
	if (FAILED(status = copy_description(&changed, about)))
		return leave(self, status);
	changed.dwFlags = (self->about.dwFlags & fixed) | (about->dwFlags & ~fixed);
	changed.guidInstance = self->about.guidInstance;
	changed.guidApplication = self->about.guidApplication;
	drop_description(&self->about);
	self->about = changed;
	self->about.dwCurrentPlayers = count_players(self);
	start_letter(&made, SESSION_CHANGED);
	put_description(self, &made, holes);
	fill_description(self, &made, holes, TRUE);
	say_to_all(self, &made, NULL);
	drop_letter(&made);
	tell_description(self);
	SetEvent(self->wakes);
	return leave(self, DPN_OK);
}

HRESULT session_return(session *self, DPNHANDLE handle)
{
	HRESULT status;
	EnterCriticalSection(&self->lock);
	status = return_parcel(self, handle);
	SetEvent(self->wakes);
	return leave(self, status);
}

/* ---- capabilities ---- */

HRESULT session_get_caps(session *self, DPN_CAPS *out)
{
	const DWORD size = out ? out->dwSize : 0;
	if (!out)
		return DPNERR_INVALIDPOINTER;
	if (!self->handler)
		return DPNERR_UNINITIALIZED;
	if (size != sizeof(DPN_CAPS) && size != sizeof(DPN_CAPS_EX))
		return DPNERR_INVALIDPARAM;
	EnterCriticalSection(&self->lock);
	memcpy(out, &self->caps, size);
	out->dwSize = size;
	return leave(self, DPN_OK);
}

HRESULT session_set_caps(session *self, const DPN_CAPS *in)
{
	if (!in)
		return DPNERR_INVALIDPOINTER;
	if (!self->handler)
		return DPNERR_UNINITIALIZED;
	if (in->dwSize != sizeof(DPN_CAPS) && in->dwSize != sizeof(DPN_CAPS_EX))
		return DPNERR_INVALIDPARAM;
	EnterCriticalSection(&self->lock);
	memcpy(&self->caps, in, in->dwSize);
	self->caps.dwSize = sizeof self->caps;
	use_caps(self);
	return leave(self, DPN_OK);
}

HRESULT session_get_provider(session *self, const GUID *provider, DPN_SP_CAPS *out)
{
	if (!provider || !out)
		return DPNERR_INVALIDPOINTER;
	if (!self->handler)
		return DPNERR_UNINITIALIZED;
	if (out->dwSize != sizeof *out)
		return DPNERR_INVALIDPARAM;
	if (!same(provider, &CLSID_DP8SP_TCPIP))
		return DPNERR_DOESNOTEXIST;
	*out = self->provider;
	return DPN_OK;
}

HRESULT session_set_provider(session *self, const GUID *provider, const DPN_SP_CAPS *in)
{
	if (!provider || !in)
		return DPNERR_INVALIDPOINTER;
	if (!self->handler)
		return DPNERR_UNINITIALIZED;
	if (in->dwSize != sizeof *in)
		return DPNERR_INVALIDPARAM;
	if (!same(provider, &CLSID_DP8SP_TCPIP))
		return DPNERR_DOESNOTEXIST;
	/* The other numbers say what the network can do. */
	self->provider.dwNumThreads = in->dwNumThreads;
	self->provider.dwBuffersPerThread = in->dwBuffersPerThread;
	self->provider.dwSystemBufferSize = in->dwSystemBufferSize;
	return DPN_OK;
}

/* ---- addresses ---- */

HRESULT session_connection(session *self, DPNID id, DPN_CONNECTION_INFO *out)
{
	const entry *one;
	DWORD size;
	if (!out)
		return DPNERR_INVALIDPOINTER;
	if ((size = out->dwSize) != sizeof *out)
		return DPNERR_INVALIDPARAM;
	EnterCriticalSection(&self->lock);
	one = self->role == IS_CLIENT ? self->host : player_of(self, id);
	if (!one || !one->line)
		return leave(self, one ? DPNERR_INVALIDPLAYER : self->own ? DPNERR_INVALIDPLAYER : DPNERR_NOCONNECTION);
	*out = one->line->info;
	out->dwSize = size;
	out->dwRoundTripLatencyMS = one->line->rtt;
	return leave(self, DPN_OK);
}

HRESULT session_address(session *self, DPNID id, IDirectPlay8Address **out)
{
	const entry *one;
	if (!out)
		return DPNERR_INVALIDPOINTER;
	*out = NULL;
	EnterCriticalSection(&self->lock);
	one = self->role == IS_CLIENT ? self->host : player_of(self, id);
	if (!one)
		return leave(self, self->own ? DPNERR_INVALIDPLAYER : DPNERR_NOCONNECTION);
	*out = address_of(one == self->own ? &self->here : one->line ? &one->line->there : &one->there);
	return leave(self, *out ? DPN_OK : DPNERR_OUTOFMEMORY);
}

HRESULT session_addresses(session *self, IDirectPlay8Address **out, DWORD *count)
{
	if (!count || (*count && !out))
		return DPNERR_INVALIDPOINTER;
	EnterCriticalSection(&self->lock);
	if (self->state != HOSTS)
		return leave(self, self->handler ? DPNERR_NOTHOST : DPNERR_UNINITIALIZED);
	if (!*count) {
		*count = 1;
		return leave(self, DPNERR_BUFFERTOOSMALL);
	}
	*count = 1;
	*out = address_of(&self->here);
	return leave(self, *out ? DPN_OK : DPNERR_OUTOFMEMORY);
}

HRESULT session_lobby(session *self, DPNHANDLE handle, IDirectPlay8LobbiedApplication *lobbied, DWORD flags)
{
	IDirectPlay8LobbiedApplication *before;
	if (flags != DPNLOBBY_REGISTER && flags != DPNLOBBY_UNREGISTER)
		return DPNERR_INVALIDFLAGS;
	if (flags == DPNLOBBY_REGISTER && !lobbied)
		return DPNERR_INVALIDPOINTER;
	EnterCriticalSection(&self->lock);
	before = self->lobbied;
	self->lobbied = flags == DPNLOBBY_REGISTER ? lobbied : NULL;
	self->lobby = flags == DPNLOBBY_REGISTER ? handle : 0;
	if (self->lobbied)
		IDirectPlay8LobbiedApplication_AddRef(self->lobbied);
	LeaveCriticalSection(&self->lock);
	if (before)
		IDirectPlay8LobbiedApplication_Release(before);
	return DPN_OK;
}
