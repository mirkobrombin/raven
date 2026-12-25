/* Sessions of DirectPlay 8 on one machine: addresses, finding and joining, a wrong password and another try, players and groups, short and long
 * messages, one that is answered when it was dealt with, the host that leaves, and a server with a client. Then a lobby starts this program again as
 * a game, and the two talk. The exit code is the line of the first check that failed; the game gives its own as a message. */
#define INITGUID
#define COBJMACROS
#include <winsock2.h>
#include <windows.h>
#include <objbase.h>
#include <dplay8.h>
#include <dpaddr.h>
#include <dplobby8.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

DEFINE_GUID(OUR_GAME, 0x6b1f3c12, 0x9d28, 0x4c1c, 0xa2, 0x03, 0x34, 0x45, 0x56, 0x67, 0x78, 0x89);

/* HESITATION is longer than a player waits before it repeats what the host did not answer. */
enum { PATIENCE = 12000, HESITATION = 800, LEFT_BEHIND = 10000, PORT = 2345, LONG_MESSAGE = 100000, MOST_EVENTS = 64 };

/* What one player hears. */
typedef struct {
	DWORD kind, number, size;
	DPNID id;
	HRESULT status;
	void *context;
	char bytes[40];
} event;

typedef struct {
	CRITICAL_SECTION lock;
	event events[MOST_EVENTS];
	DWORD count, sum;
	DPNID own;
} ear;

static ear ears[3], lobby_ear;
static IDirectPlay8Peer *peers[3];
static BYTE bytes[LONG_MESSAGE];
static DPNHANDLE kept;
static BOOL hesitates;
static char greeting[] = "who hosts?", answer[] = "I do", hello[] = "let me in", welcome[] = "come in";
static WCHAR session_name[] = L"The session", password[] = L"sesame", wrong[] = L"open";

/* ---- hearing ---- */

static void note(ear *self, event one, const void *data)
{
	EnterCriticalSection(&self->lock);
	if (data)
		CopyMemory(one.bytes, data, min(one.size, sizeof one.bytes));
	if (self->count < MOST_EVENTS)
		self->events[self->count++] = one;
	LeaveCriticalSection(&self->lock);
}

static BOOL hears(ear *self, DWORD kind, event *out)
{
	const DWORD began = GetTickCount();
	BOOL found = FALSE;
	DWORD index;
	do {
		EnterCriticalSection(&self->lock);
		for (index = 0; index < self->count && self->events[index].kind != kind; ++index)
			;
		if ((found = index < self->count)) {
			*out = self->events[index];
			MoveMemory(self->events + index, self->events + index + 1, (--self->count - index) * sizeof *self->events);
		}
		LeaveCriticalSection(&self->lock);
		if (!found)
			Sleep(2);
	} while (!found && GetTickCount() - began < PATIENCE);
	return found;
}

static BOOL heard_nothing(ear *self, DWORD kind)
{
	BOOL found = FALSE;
	DWORD index;
	EnterCriticalSection(&self->lock);
	for (index = 0; index < self->count; ++index)
		found |= self->events[index].kind == kind;
	LeaveCriticalSection(&self->lock);
	return !found;
}

static void forget(ear *self)
{
	EnterCriticalSection(&self->lock);
	self->count = 0;
	LeaveCriticalSection(&self->lock);
}

static HRESULT WINAPI hear(void *context, DWORD kind, void *message)
{
	ear *const self = context;
	switch (kind) {
	case DPN_MSGID_CREATE_PLAYER: {
		DPNMSG_CREATE_PLAYER *const one = message;
		one->pvPlayerContext = (void *)(ULONG_PTR)(one->dpnidPlayer ^ 0x55);
		note(self, (event){kind, .id = one->dpnidPlayer}, NULL);
		break;
	}
	case DPN_MSGID_DESTROY_PLAYER: {
		const DPNMSG_DESTROY_PLAYER *const one = message;
		note(self, (event){kind, one->dwReason, .id = one->dpnidPlayer, .context = one->pvPlayerContext}, NULL);
		break;
	}
	case DPN_MSGID_CREATE_GROUP: {
		const DPNMSG_CREATE_GROUP *const one = message;
		note(self, (event){kind, one->dpnidOwner, .id = one->dpnidGroup, .context = one->pvGroupContext}, NULL);
		break;
	}
	case DPN_MSGID_DESTROY_GROUP: {
		const DPNMSG_DESTROY_GROUP *const one = message;
		note(self, (event){kind, one->dwReason, .id = one->dpnidGroup}, NULL);
		break;
	}
	case DPN_MSGID_ADD_PLAYER_TO_GROUP:
	case DPN_MSGID_REMOVE_PLAYER_FROM_GROUP: {
		const DPNMSG_ADD_PLAYER_TO_GROUP *const one = message;
		note(self, (event){kind, one->dpnidGroup, .id = one->dpnidPlayer}, NULL);
		break;
	}
	case DPN_MSGID_ENUM_HOSTS_QUERY: {
		DPNMSG_ENUM_HOSTS_QUERY *const one = message;
		if (one->dwReceivedDataSize != sizeof greeting || lstrcmpA(one->pvReceivedData, greeting) || one->dwMaxResponseDataSize < sizeof answer)
			return DPNERR_GENERIC;
		one->pvResponseData = answer;
		one->dwResponseDataSize = sizeof answer;
		break;
	}
	case DPN_MSGID_ENUM_HOSTS_RESPONSE: {
		const DPNMSG_ENUM_HOSTS_RESPONSE *const one = message;
		if (one->pApplicationDescription->pwszSessionName && !lstrcmpW(one->pApplicationDescription->pwszSessionName, session_name)) {
			DWORD port = 0, size = sizeof port, type;
			IDirectPlay8Address_GetComponentByName(one->pAddressSender, DPNA_KEY_PORT, &port, &size, &type);
			note(self, (event){kind, port, one->dwResponseDataSize, one->pApplicationDescription->dwCurrentPlayers, .context = one->pvUserContext}, one->pvResponseData);
		}
		break;
	}
	case DPN_MSGID_INDICATE_CONNECT: {
		DPNMSG_INDICATE_CONNECT *const one = message;
		if (one->dwUserConnectDataSize != sizeof hello || lstrcmpA(one->pvUserConnectData, hello))
			return DPNERR_GENERIC;
		if (hesitates)
			Sleep(HESITATION);
		one->pvReplyData = welcome;
		one->dwReplyDataSize = sizeof welcome;
		break;
	}
	case DPN_MSGID_CONNECT_COMPLETE: {
		const DPNMSG_CONNECT_COMPLETE *const one = message;
		self->own = one->dpnidLocal;
		note(self, (event){kind, one->hAsyncOp, one->dwApplicationReplyDataSize, one->dpnidLocal, one->hResultCode, one->pvUserContext}, one->pvApplicationReplyData);
		break;
	}
	case DPN_MSGID_ASYNC_OP_COMPLETE: {
		const DPNMSG_ASYNC_OP_COMPLETE *const one = message;
		note(self, (event){kind, one->hAsyncOp, .status = one->hResultCode, .context = one->pvUserContext}, NULL);
		break;
	}
	case DPN_MSGID_SEND_COMPLETE: {
		const DPNMSG_SEND_COMPLETE *const one = message;
		note(self, (event){kind, one->hAsyncOp, .status = one->hResultCode, .context = one->pvUserContext}, NULL);
		break;
	}
	case DPN_MSGID_RECEIVE: {
		const DPNMSG_RECEIVE *const one = message;
		DWORD index, sum = 0;
		for (index = 0; index < one->dwReceiveDataSize; ++index)
			sum = sum * 31 + one->pReceiveData[index];
		note(self, (event){kind, sum, one->dwReceiveDataSize, one->dpnidSender, (HRESULT)one->dwReceiveFlags, one->pvPlayerContext}, one->pReceiveData);
		/* The one that begins with a K is kept for a while. */
		if (one->dwReceiveDataSize && *one->pReceiveData == 'K') {
			kept = one->hBufferHandle;
			return DPNSUCCESS_PENDING;
		}
		break;
	}
	case DPN_MSGID_HOST_MIGRATE: note(self, (event){kind, .id = ((const DPNMSG_HOST_MIGRATE *)message)->dpnidNewHost}, NULL); break;
	case DPN_MSGID_PEER_INFO: note(self, (event){kind, .id = ((const DPNMSG_PEER_INFO *)message)->dpnidPeer}, NULL); break;
	case DPN_MSGID_TERMINATE_SESSION: {
		const DPNMSG_TERMINATE_SESSION *const one = message;
		note(self, (event){kind, .size = one->dwTerminateDataSize, .status = one->hResultCode}, one->pvTerminateData);
		break;
	}
	default: note(self, (event){kind}, NULL); break;
	}
	return DPN_OK;
}

/* ---- addresses ---- */

static HRESULT new_address(const WCHAR *host, DWORD port, IDirectPlay8Address **out)
{
	HRESULT status = CoCreateInstance(&CLSID_DirectPlay8Address, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectPlay8Address, (void **)out);
	if (SUCCEEDED(status))
		status = IDirectPlay8Address_SetSP(*out, &CLSID_DP8SP_TCPIP);
	if (SUCCEEDED(status) && host)
		status = IDirectPlay8Address_AddComponent(*out, DPNA_KEY_HOSTNAME, host, (lstrlenW(host) + 1) * sizeof *host, DPNA_DATATYPE_STRING);
	if (SUCCEEDED(status) && port)
		status = IDirectPlay8Address_AddComponent(*out, DPNA_KEY_PORT, &port, sizeof port, DPNA_DATATYPE_DWORD);
	return status;
}

static int check_addresses(void)
{
	static char source[] = "x-directplay:/provider=%7BEBFE7BA0-628D-11D2-AE0F-006097B01411%7D;hostname=a%20b;port=77#more";
	IDirectPlay8Address *one, *other;
	IDirectPlay8AddressIP *ip;
	char url[256];
	WCHAR text[64];
	DWORD size = 0, type, count, port;
	GUID provider;
	CHECK(new_address(L"127.0.0.1", 99, &one) == S_OK);
	CHECK(IDirectPlay8Address_GetURLA(one, NULL, &size) == DPNERR_BUFFERTOOSMALL && size && size < sizeof url);
	CHECK(IDirectPlay8Address_GetURLA(one, url, &size) == S_OK && !url[size - 1] && lstrlenA(url) == (int)size - 1);
	CHECK(CoCreateInstance(&CLSID_DirectPlay8Address, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectPlay8Address, (void **)&other) == S_OK);
	CHECK(IDirectPlay8Address_BuildFromURLA(other, url) == S_OK && IDirectPlay8Address_IsEqual(one, other) == DPNSUCCESS_EQUAL);
	CHECK(IDirectPlay8Address_BuildFromURLA(other, source) == S_OK && IDirectPlay8Address_IsEqual(one, other) == DPNSUCCESS_NOTEQUAL);
	CHECK(IDirectPlay8Address_GetNumComponents(other, &count) == S_OK && count == 3);
	CHECK(IDirectPlay8Address_GetSP(other, &provider) == S_OK && IsEqualGUID(&provider, &CLSID_DP8SP_TCPIP));
	size = sizeof text;
	CHECK(IDirectPlay8Address_GetComponentByName(other, DPNA_KEY_HOSTNAME, text, &size, &type) == S_OK);
	CHECK(type == DPNA_DATATYPE_STRING && size == 4 * sizeof *text && !lstrcmpW(text, L"a b"));
	size = sizeof port;
	CHECK(IDirectPlay8Address_GetComponentByName(other, DPNA_KEY_PORT, &port, &size, &type) == S_OK && type == DPNA_DATATYPE_DWORD && port == 77);
	size = 0;
	CHECK(IDirectPlay8Address_GetUserData(other, NULL, &size) == DPNERR_BUFFERTOOSMALL && size == 4);
	CHECK(IDirectPlay8Address_GetUserData(other, text, &size) == S_OK && !memcmp(text, "more", 4));
	IDirectPlay8Address_Release(other);
	CHECK(IDirectPlay8Address_QueryInterface(one, &IID_IDirectPlay8AddressIP, (void **)&ip) == S_OK);
	ip->lpVtbl->Release(ip);
	IDirectPlay8Address_Release(one);
	return 0;
}

/* ---- a session of peers ---- */

static const DPN_APPLICATION_DESC about = {.dwSize = sizeof about, .dwFlags = DPNSESSION_MIGRATE_HOST | DPNSESSION_REQUIREPASSWORD, .guidApplication = {0x6b1f3c12,
	0x9d28, 0x4c1c, {0xa2, 0x03, 0x34, 0x45, 0x56, 0x67, 0x78, 0x89}}, .dwMaxPlayers = 5, .pwszSessionName = session_name, .pwszPassword = password};

static int make_peer(DWORD index, WCHAR *name)
{
	const DPN_PLAYER_INFO info = {.dwSize = sizeof info, .dwInfoFlags = DPNINFO_NAME, .pwszName = name};
	CHECK(CoCreateInstance(&CLSID_DirectPlay8Peer, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectPlay8Peer, (void **)&peers[index]) == S_OK);
	CHECK(IDirectPlay8Peer_SetPeerInfo(peers[index], &info, NULL, NULL, DPNSETPEERINFO_SYNC) == DPNERR_UNINITIALIZED);
	CHECK(IDirectPlay8Peer_Initialize(peers[index], &ears[index], hear, 0) == S_OK);
	CHECK(IDirectPlay8Peer_SetPeerInfo(peers[index], &info, NULL, NULL, DPNSETPEERINFO_SYNC) == S_OK);
	return 0;
}

static int join(DWORD index)
{
	DPN_APPLICATION_DESC wanted = {.dwSize = sizeof wanted, .guidApplication = OUR_GAME, .pwszPassword = wrong, .dwFlags = DPNSESSION_REQUIREPASSWORD};
	IDirectPlay8Address *device, *host;
	DPNHANDLE handle;
	event one;
	CHECK(new_address(NULL, 0, &device) == S_OK && new_address(L"127.0.0.1", PORT, &host) == S_OK);
	CHECK(IDirectPlay8Peer_Connect(peers[index], &wanted, host, device, NULL, NULL, hello, sizeof hello, NULL, NULL, NULL, DPNCONNECT_SYNC) == DPNERR_INVALIDPASSWORD);
	wanted.pwszPassword = password;
	CHECK(IDirectPlay8Peer_Connect(peers[index], &wanted, host, device, NULL, NULL, hello, sizeof hello, NULL, &one, &handle, 0) == DPNSUCCESS_PENDING && handle);
	CHECK(hears(&ears[index], DPN_MSGID_CONNECT_COMPLETE, &one));
	CHECK(one.status == S_OK && one.number == handle && one.id && one.size == sizeof welcome && !lstrcmpA(one.bytes, welcome));
	IDirectPlay8Address_Release(host);
	IDirectPlay8Address_Release(device);
	return 0;
}

static int check_search(void)
{
	DPN_APPLICATION_DESC wanted = {.dwSize = sizeof wanted, .guidApplication = OUR_GAME};
	IDirectPlay8Address *device, *host;
	DPNHANDLE handle;
	event one;
	CHECK(new_address(NULL, 0, &device) == S_OK && new_address(L"127.0.0.1", 0, &host) == S_OK);
	/* Without a port, every host of the machine is asked at the one they share. */
	CHECK(IDirectPlay8Peer_EnumHosts(peers[1], &wanted, host, device, greeting, sizeof greeting, 0, 200, 500, &one, &handle, 0) == DPNSUCCESS_PENDING);
	CHECK(hears(&ears[1], DPN_MSGID_ENUM_HOSTS_RESPONSE, &one));
	CHECK(one.number == PORT && one.id == 1 && one.size == sizeof answer && !lstrcmpA(one.bytes, answer) && one.context);
	CHECK(IDirectPlay8Peer_CancelAsyncOperation(peers[1], handle, 0) == S_OK);
	CHECK(hears(&ears[1], DPN_MSGID_ASYNC_OP_COMPLETE, &one) && one.number == handle && one.status == DPNERR_USERCANCEL);
	forget(&ears[1]);
	IDirectPlay8Address_Release(host);
	IDirectPlay8Address_Release(device);
	return 0;
}

static int check_messages(void)
{
	DPN_BUFFER_DESC parts[2] = {{3, (BYTE *)"abc"}, {4, (BYTE *)"def"}}, whole = {sizeof bytes, bytes};
	DWORD index, sum = 0;
	DPNHANDLE handle;
	event one;
	CHECK(IDirectPlay8Peer_SendTo(peers[1], ears[0].own, parts, 2, 0, NULL, NULL, DPNSEND_SYNC | DPNSEND_GUARANTEED) == S_OK);
	CHECK(hears(&ears[0], DPN_MSGID_RECEIVE, &one) && one.id == ears[1].own && one.size == 7 && !lstrcmpA(one.bytes, "abcdef"));
	CHECK(one.status & DPNRECEIVE_GUARANTEED && one.context == (void *)(ULONG_PTR)(ears[1].own ^ 0x55));
	/* Everybody hears a message for all, unless the sender does not want to. */
	CHECK(IDirectPlay8Peer_SendTo(peers[0], DPNID_ALL_PLAYERS_GROUP, parts, 1, 0, NULL, &handle, DPNSEND_GUARANTEED) == DPNSUCCESS_PENDING);
	CHECK(hears(&ears[0], DPN_MSGID_RECEIVE, &one) && one.id == ears[0].own && hears(&ears[1], DPN_MSGID_RECEIVE, &one) && hears(&ears[2], DPN_MSGID_RECEIVE, &one));
	CHECK(hears(&ears[0], DPN_MSGID_SEND_COMPLETE, &one) && one.number == handle && one.status == S_OK);
	for (index = 0; index < sizeof bytes; ++index)
		sum = sum * 31 + (bytes[index] = (BYTE)(index * 7 + (index >> 8)));
	CHECK(IDirectPlay8Peer_SendTo(peers[2], 0, &whole, 1, 0, NULL, &handle, DPNSEND_GUARANTEED | DPNSEND_NOLOOPBACK) == DPNSUCCESS_PENDING);
	CHECK(hears(&ears[0], DPN_MSGID_RECEIVE, &one) && one.size == sizeof bytes && one.number == sum);
	CHECK(hears(&ears[1], DPN_MSGID_RECEIVE, &one) && one.size == sizeof bytes && one.number == sum && one.id == ears[2].own);
	CHECK(hears(&ears[2], DPN_MSGID_SEND_COMPLETE, &one) && one.status == S_OK && heard_nothing(&ears[2], DPN_MSGID_RECEIVE));
	/* The sender hears of the end only once the message was given back. */
	parts[0].pBufferData = (BYTE *)"Kept";
	CHECK(IDirectPlay8Peer_SendTo(peers[1], ears[2].own, parts, 1, 0, NULL, &handle, DPNSEND_GUARANTEED | DPNSEND_COMPLETEONPROCESS) == DPNSUCCESS_PENDING);
	CHECK(hears(&ears[2], DPN_MSGID_RECEIVE, &one) && one.size == 3 && kept);
	Sleep(150);
	CHECK(heard_nothing(&ears[1], DPN_MSGID_SEND_COMPLETE) && IDirectPlay8Peer_ReturnBuffer(peers[2], kept, 0) == S_OK);
	CHECK(hears(&ears[1], DPN_MSGID_SEND_COMPLETE, &one) && one.number == handle && one.status == S_OK);
	CHECK(IDirectPlay8Peer_ReturnBuffer(peers[2], kept, 0) == DPNERR_INVALIDHANDLE);
	return 0;
}

static int check_groups(void)
{
	const DPN_GROUP_INFO info = {.dwSize = sizeof info, .dwInfoFlags = DPNINFO_NAME, .pwszName = L"Reds", .dwGroupFlags = DPNGROUP_AUTODESTRUCT};
	DPN_PLAYER_INFO changed = {.dwSize = sizeof changed, .dwInfoFlags = DPNINFO_DATA, .pvData = "seven", .dwDataSize = 6};
	DPN_BUFFER_DESC part = {2, (BYTE *)"g"};
	union {
		DPN_GROUP_INFO group;
		DPN_PLAYER_INFO player;
		BYTE room[256];
	} shown;
	DWORD index, size, count = 3;
	void *context;
	DPNID ids[3], group;
	event one;
	CHECK(IDirectPlay8Peer_CreateGroup(peers[1], &info, &shown, NULL, NULL, DPNCREATEGROUP_SYNC) == S_OK);
	for (index = 0; index < 3; ++index) {
		CHECK(hears(&ears[index], DPN_MSGID_CREATE_GROUP, &one) && one.number == ears[1].own && one.context == (index == 1 ? &shown : NULL));
		group = one.id;
	}
	size = sizeof shown;
	CHECK(IDirectPlay8Peer_GetGroupInfo(peers[2], group, &shown.group, &size, 0) == S_OK && !lstrcmpW(shown.group.pwszName, L"Reds"));
	CHECK(shown.group.dwGroupFlags == DPNGROUP_AUTODESTRUCT);
	CHECK(IDirectPlay8Peer_GetGroupContext(peers[1], group, &context, 0) == S_OK && context == &shown);
	CHECK(IDirectPlay8Peer_AddPlayerToGroup(peers[1], group, ears[2].own, NULL, NULL, DPNADDPLAYERTOGROUP_SYNC) == S_OK);
	CHECK(IDirectPlay8Peer_AddPlayerToGroup(peers[1], group, ears[2].own, NULL, NULL, DPNADDPLAYERTOGROUP_SYNC) == DPNERR_PLAYERALREADYINGROUP);
	CHECK(hears(&ears[0], DPN_MSGID_ADD_PLAYER_TO_GROUP, &one) && one.number == group && one.id == ears[2].own);
	CHECK(IDirectPlay8Peer_EnumGroupMembers(peers[0], group, ids, &count, 0) == S_OK && count == 1 && ids[0] == ears[2].own);
	count = 0;
	CHECK(IDirectPlay8Peer_EnumPlayersAndGroups(peers[0], NULL, &count, DPNENUM_PLAYERS | DPNENUM_GROUPS) == DPNERR_BUFFERTOOSMALL && count == 4);
	CHECK(IDirectPlay8Peer_SendTo(peers[0], group, &part, 1, 0, NULL, NULL, DPNSEND_SYNC | DPNSEND_GUARANTEED) == S_OK);
	CHECK(hears(&ears[2], DPN_MSGID_RECEIVE, &one) && !lstrcmpA(one.bytes, "g") && heard_nothing(&ears[1], DPN_MSGID_RECEIVE));
	CHECK(IDirectPlay8Peer_SetPeerInfo(peers[1], &changed, NULL, NULL, DPNSETPEERINFO_SYNC) == S_OK);
	CHECK(hears(&ears[2], DPN_MSGID_PEER_INFO, &one) && one.id == ears[1].own);
	size = 0;
	CHECK(IDirectPlay8Peer_GetPeerInfo(peers[2], ears[1].own, NULL, &size, 0) == DPNERR_BUFFERTOOSMALL && size <= sizeof shown);
	CHECK(IDirectPlay8Peer_GetPeerInfo(peers[2], ears[1].own, &shown.player, &size, 0) == S_OK && !lstrcmpW(shown.player.pwszName, L"Second"));
	CHECK(shown.player.dwDataSize == 6 && !lstrcmpA(shown.player.pvData, "seven") && !shown.player.dwPlayerFlags);
	return 0;
}

static int check_peers(void)
{
	IDirectPlay8Address *device;
	DWORD index, began, size = 0;
	event one;
	int line;
	if ((line = make_peer(0, L"First")) || (line = make_peer(1, L"Second")) || (line = make_peer(2, L"Third")))
		return line;
	CHECK(new_address(NULL, PORT, &device) == S_OK);
	CHECK(IDirectPlay8Peer_Host(peers[0], &about, &device, 1, NULL, NULL, NULL, 0) == S_OK);
	IDirectPlay8Address_Release(device);
	CHECK(hears(&ears[0], DPN_MSGID_CREATE_PLAYER, &one));
	ears[0].own = one.id;
	if ((line = check_search()))
		return line;
	/* While the host thinks about the second try, nothing of the refused one may end it. */
	hesitates = TRUE;
	line = join(1);
	hesitates = FALSE;
	if (line || (line = join(2)))
		return line;
	/* Each has heard of itself and of the other two. */
	for (index = 0; index < 3; ++index)
		CHECK((!index || hears(&ears[index], DPN_MSGID_CREATE_PLAYER, &one)) && hears(&ears[index], DPN_MSGID_CREATE_PLAYER, &one) &&
			hears(&ears[index], DPN_MSGID_CREATE_PLAYER, &one));
	CHECK(IDirectPlay8Peer_GetApplicationDesc(peers[2], NULL, &size, 0) == DPNERR_BUFFERTOOSMALL && size > sizeof about);
	if ((line = check_messages()) || (line = check_groups()))
		return line;
	/* The oldest of those who stay is the next host, who may then end everything; the group stays, since its owner does. */
	began = GetTickCount();
	CHECK(IDirectPlay8Peer_Close(peers[0], 0) == S_OK);
	for (index = 1; index < 3; ++index) {
		CHECK(hears(&ears[index], DPN_MSGID_DESTROY_PLAYER, &one) && one.id == ears[0].own && one.context == (void *)(ULONG_PTR)(ears[0].own ^ 0x55));
		CHECK(hears(&ears[index], DPN_MSGID_HOST_MIGRATE, &one) && one.id == ears[1].own && heard_nothing(&ears[index], DPN_MSGID_DESTROY_GROUP));
	}
	CHECK(IDirectPlay8Peer_TerminateSession(peers[2], NULL, 0, 0) == DPNERR_NOTHOST);
	CHECK(IDirectPlay8Peer_TerminateSession(peers[1], "bye", 4, 0) == S_OK);
	CHECK(hears(&ears[2], DPN_MSGID_TERMINATE_SESSION, &one) && one.status == DPNERR_HOSTTERMINATEDSESSION && one.size == 4 && !lstrcmpA(one.bytes, "bye"));
	for (index = 0; index < 3; ++index)
		CHECK(!IDirectPlay8Peer_Release(peers[index]));
	/* A line that nobody answers any more holds its player for ten seconds. */
	CHECK(GetTickCount() - began < LEFT_BEHIND);
	return 0;
}

/* ---- a server ---- */

static int check_server(void)
{
	DPN_APPLICATION_DESC open = {.dwSize = sizeof open, .dwFlags = DPNSESSION_CLIENT_SERVER, .guidApplication = OUR_GAME};
	DPN_BUFFER_DESC part = {5, (BYTE *)"tick"};
	IDirectPlay8Address *device, *host;
	IDirectPlay8Server *server;
	IDirectPlay8Client *client;
	event one;
	forget(&ears[0]);
	forget(&ears[1]);
	CHECK(CoCreateInstance(&CLSID_DirectPlay8Server, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectPlay8Server, (void **)&server) == S_OK);
	CHECK(CoCreateInstance(&CLSID_DirectPlay8Client, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectPlay8Client, (void **)&client) == S_OK);
	CHECK(IDirectPlay8Server_Initialize(server, &ears[0], hear, 0) == S_OK && IDirectPlay8Client_Initialize(client, &ears[1], hear, 0) == S_OK);
	CHECK(new_address(NULL, PORT + 1, &device) == S_OK && new_address(L"127.0.0.1", PORT + 1, &host) == S_OK);
	CHECK(IDirectPlay8Server_Host(server, &open, &device, 1, NULL, NULL, NULL, 0) == S_OK && hears(&ears[0], DPN_MSGID_CREATE_PLAYER, &one));
	IDirectPlay8Address_Release(device);
	CHECK(new_address(NULL, 0, &device) == S_OK);
	CHECK(IDirectPlay8Client_Connect(client, &open, host, device, NULL, NULL, hello, sizeof hello, NULL, NULL, DPNCONNECT_SYNC) == S_OK);
	CHECK(hears(&ears[0], DPN_MSGID_CREATE_PLAYER, &one));
	CHECK(IDirectPlay8Server_SendTo(server, one.id, &part, 1, 0, NULL, NULL, DPNSEND_SYNC | DPNSEND_GUARANTEED) == S_OK);
	CHECK(hears(&ears[1], DPN_MSGID_RECEIVE, &one) && !lstrcmpA(one.bytes, "tick"));
	CHECK(IDirectPlay8Client_Send(client, &part, 1, 0, NULL, NULL, DPNSEND_SYNC) == S_OK && hears(&ears[0], DPN_MSGID_RECEIVE, &one));
	CHECK(IDirectPlay8Server_DestroyClient(server, one.id, "out", 4, 0) == S_OK);
	CHECK(hears(&ears[1], DPN_MSGID_TERMINATE_SESSION, &one) && one.size == 4 && !lstrcmpA(one.bytes, "out"));
	CHECK(hears(&ears[0], DPN_MSGID_DESTROY_PLAYER, &one) && one.number == DPNDESTROYPLAYERREASON_HOSTDESTROYEDPLAYER);
	CHECK(!IDirectPlay8Client_Release(client) && !IDirectPlay8Server_Release(server));
	IDirectPlay8Address_Release(host);
	IDirectPlay8Address_Release(device);
	return 0;
}

/* ---- a lobby ---- */

static HRESULT WINAPI hear_lobby(void *context, DWORD kind, void *message)
{
	ear *const self = context;
	if (kind == DPL_MSGID_CONNECT) {
		const DPL_MESSAGE_CONNECT *const one = message;
		const DPL_CONNECTION_SETTINGS *const how = one->pdplConnectionSettings;
		const BOOL right = how && how->dwFlags == DPLCONNECTSETTINGS_HOST && how->pwszPlayerName && !lstrcmpW(how->pwszPlayerName, L"Somebody") &&
			how->pdp8HostAddress && IsEqualGUID(&how->dpnAppDesc.guidApplication, &OUR_GAME);
		note(self, (event){kind, right, one->dwLobbyConnectDataSize, one->hConnectId}, one->pvLobbyConnectData);
	} else if (kind == DPL_MSGID_RECEIVE) {
		const DPL_MESSAGE_RECEIVE *const one = message;
		note(self, (event){kind, .size = one->dwBufferSize, .id = one->hSender}, one->pBuffer);
	} else if (kind == DPL_MSGID_SESSION_STATUS)
		note(self, (event){kind, ((const DPL_MESSAGE_SESSION_STATUS *)message)->dwStatus}, NULL);
	else
		note(self, (event){kind}, NULL);
	return DPN_OK;
}

/* The game that the lobby started. */
static int play_game(IDirectPlay8LobbiedApplication *game, DPNHANDLE *handle)
{
	event one;
	CHECK(IDirectPlay8LobbiedApplication_Initialize(game, &lobby_ear, hear_lobby, handle, 0) == S_OK && *handle);
	/* The lobby is heard before the game goes on. */
	CHECK(!heard_nothing(&lobby_ear, DPL_MSGID_CONNECT));
	CHECK(hears(&lobby_ear, DPL_MSGID_CONNECT, &one) && one.number && one.id == *handle && one.size == 5 && !lstrcmpA(one.bytes, "data"));
	CHECK(hears(&lobby_ear, DPL_MSGID_RECEIVE, &one) && !lstrcmpA(one.bytes, "ready?"));
	CHECK(IDirectPlay8LobbiedApplication_UpdateStatus(game, *handle, DPLSESSION_CONNECTED, 0) == S_OK);
	return 0;
}

static void run_game(void)
{
	IDirectPlay8LobbiedApplication *game;
	DPNHANDLE handle = 0;
	event one;
	int line;
	if (FAILED(CoCreateInstance(&CLSID_DirectPlay8LobbiedApplication, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectPlay8LobbiedApplication, (void **)&game)))
		return;
	line = play_game(game, &handle);
	IDirectPlay8LobbiedApplication_Send(game, handle, (BYTE *)&line, sizeof line, 0);
	hears(&lobby_ear, DPL_MSGID_DISCONNECT, &one);
	IDirectPlay8LobbiedApplication_Release(game);
}

static int check_lobby(void)
{
	WCHAR path[MAX_PATH], file[MAX_PATH], options[] = L"game", title[] = L"Raven game";
	DPL_PROGRAM_DESC program = {.dwSize = sizeof program, .guidApplication = OUR_GAME, .pwszApplicationName = title, .pwszCommandLine = options};
	DPL_CONNECTION_SETTINGS settings = {.dwSize = sizeof settings, .dwFlags = DPLCONNECTSETTINGS_HOST, .pwszPlayerName = L"Somebody"};
	DPL_CONNECT_INFO connect = {.dwSize = sizeof connect, .dwFlags = DPLCONNECT_LAUNCHNEW, .guidApplication = OUR_GAME, .pdplConnectionSettings = &settings,
		.pvLobbyConnectData = "data", .dwLobbyConnectDataSize = 5};
	union {
		DPL_APPLICATION_INFO one;
		BYTE room[512];
	} found;
	IDirectPlay8LobbiedApplication *game;
	IDirectPlay8LobbyClient *lobby;
	DWORD size = sizeof found, count = 0, index;
	DPNHANDLE handle, none = 1;
	event one;
	GUID identity = OUR_GAME;
	GetModuleFileNameW(NULL, path, MAX_PATH);
	for (index = lstrlenW(path); index && path[index - 1] != '\\'; --index)
		;
	lstrcpyW(file, path + index);
	path[index] = 0;
	program.pwszExecutablePath = program.pwszCurrentDirectory = path;
	program.pwszExecutableFilename = file;
	CHECK(CoCreateInstance(&CLSID_DirectPlay8LobbiedApplication, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectPlay8LobbiedApplication, (void **)&game) == S_OK);
	CHECK(IDirectPlay8LobbiedApplication_Initialize(game, &lobby_ear, hear_lobby, &none, 0) == S_OK && !none);
	CHECK(IDirectPlay8LobbiedApplication_RegisterProgram(game, &program, 0) == S_OK);
	CHECK(CoCreateInstance(&CLSID_DirectPlay8LobbyClient, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectPlay8LobbyClient, (void **)&lobby) == S_OK);
	CHECK(IDirectPlay8LobbyClient_Initialize(lobby, &lobby_ear, hear_lobby, 0) == S_OK);
	CHECK(IDirectPlay8LobbyClient_EnumLocalPrograms(lobby, &identity, found.room, &size, &count, 0) == S_OK && count == 1);
	CHECK(!lstrcmpW(found.one.pwszApplicationName, title) && found.one.dwNumRunning == 1 && !found.one.dwNumWaiting);
	settings.dpnAppDesc = (DPN_APPLICATION_DESC){.dwSize = sizeof settings.dpnAppDesc, .guidApplication = OUR_GAME, .pwszSessionName = session_name};
	CHECK(new_address(L"127.0.0.1", PORT, &settings.pdp8HostAddress) == S_OK);
	CHECK(IDirectPlay8LobbyClient_ConnectApplication(lobby, &connect, NULL, &handle, 20000, 0) == S_OK && handle);
	IDirectPlay8Address_Release(settings.pdp8HostAddress);
	CHECK(IDirectPlay8LobbyClient_Send(lobby, handle, (BYTE *)"ready?", 7, 0) == S_OK);
	CHECK(hears(&lobby_ear, DPL_MSGID_RECEIVE, &one) && one.size == sizeof(int));
	if (*(const int *)one.bytes)
		return *(const int *)one.bytes;
	CHECK(hears(&lobby_ear, DPL_MSGID_SESSION_STATUS, &one) && one.number == DPLSESSION_CONNECTED);
	CHECK(IDirectPlay8LobbyClient_ReleaseApplication(lobby, handle, 0) == S_OK);
	CHECK(IDirectPlay8LobbiedApplication_UnRegisterProgram(game, &identity, 0) == S_OK);
	CHECK(!IDirectPlay8LobbyClient_Release(lobby) && !IDirectPlay8LobbiedApplication_Release(game));
	return 0;
}

int raven_entry(void)
{
	const WCHAR *const line = GetCommandLineW();
	const int length = lstrlenW(line);
	DWORD index;
	int failed;
	CHECK(SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED)));
	for (index = 0; index < 3; ++index)
		InitializeCriticalSection(&ears[index].lock);
	InitializeCriticalSection(&lobby_ear.lock);
	if (length > 4 && !lstrcmpW(line + length - 4, L"game")) {
		run_game();
		return 0;
	}
	if ((failed = check_addresses()) || (failed = check_peers()) || (failed = check_server()) || (failed = check_lobby()))
		return failed;
	return 0;
}
