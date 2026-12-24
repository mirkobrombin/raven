/* A session of DirectPlay between three machines, which are three objects of this program: finding and joining it, players, groups, texts, short and
 * long messages, a password, and the host that leaves. Then a lobby starts this program again as a game, which joins by the way it was told. The
 * exit code is the line of the first check that failed; the game gives its own as a message. */
#define INITGUID
#define COBJMACROS
#include <winsock2.h>
#include <windows.h>
#include <objbase.h>
#include <dplay.h>
#include <dplobby.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

DEFINE_GUID(OUR_GAME, 0x5a0f3c11, 0x9d27, 0x4c1b, 0xa1, 0x02, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88);

enum { PATIENCE = 8000, LOOK = 700, LONG_DATAGRAM = 200000, LONG_MESSAGE = 1500000 };

static IDirectPlayLobby3 *lobby;
static BYTE address[256];
static DWORD address_size = sizeof address;
static union {
	DPMSG_GENERIC any;
	DPMSG_CREATEPLAYERORGROUP created;
	DPMSG_DESTROYPLAYERORGROUP gone;
	DPMSG_ADDPLAYERTOGROUP joined;
	DPMSG_SETPLAYERORGROUPDATA data;
	DPMSG_SETPLAYERORGROUPNAME name;
	DPMSG_SETSESSIONDESC session;
	DPMSG_CHAT chat;
	char text[2000000];
} message;
static BYTE bytes[LONG_MESSAGE];
static DWORD length;
static DPID from, to;

/* ---- messages ---- */

static HRESULT say(IDirectPlay4 *play, DPID sender, DPID receiver, DWORD flags, const char *text)
{
	return IDirectPlayX_Send(play, sender, receiver, flags, (void *)text, lstrlenA(text) + 1);
}

static BOOL take(IDirectPlay4 *play, DPID player)
{
	const DWORD start = GetTickCount();
	HRESULT status;
	do {
		length = sizeof message;
		to = player;
		status = IDirectPlayX_Receive(play, &from, &to, DPRECEIVE_TOPLAYER, &message, &length);
		if (status == DP_OK)
			return TRUE;
		Sleep(5);
	} while (status == DPERR_NOMESSAGES && GetTickCount() - start < PATIENCE);
	return FALSE;
}

/* Leaves out what comes before a message of the system. */
static BOOL take_system(IDirectPlay4 *play, DPID player, DWORD kind)
{
	while (take(play, player))
		if (from == DPID_SYSMSG && message.any.dwType == kind)
			return TRUE;
	return FALSE;
}

static BOOL take_bytes(IDirectPlay4 *play, DPID player, DPID sender, const void *wanted, DWORD size)
{
	while (take(play, player))
		if (from == sender)
			return length == size && !memcmp(message.text, wanted, size);
	return FALSE;
}

/* ---- addresses and objects ---- */

static BOOL CALLBACK count_part(REFGUID type, DWORD size, LPCVOID data, LPVOID context)
{
	(void)data;
	if (IsEqualGUID(type, &DPAID_INet) && size == sizeof "127.0.0.1")
		*(int *)context += 10;
	++*(int *)context;
	return TRUE;
}

static int check_address(void)
{
	const DPCOMPOUNDADDRESSELEMENT parts[] = {{DPAID_ServiceProvider, sizeof(GUID), (void *)&DPSPGUID_TCPIP}, {DPAID_INet, sizeof "127.0.0.1", (void *)"127.0.0.1"}};
	DWORD size = 0;
	int count = 0;
	CHECK(CoCreateInstance(&CLSID_DirectPlayLobby, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectPlayLobby3A, (void **)&lobby) == S_OK);
	CHECK(IDirectPlayLobby_CreateCompoundAddress(lobby, parts, 2, NULL, &size) == DPERR_BUFFERTOOSMALL && size == 3 * 20 + 4 + 16 + 10);
	CHECK(IDirectPlayLobby_CreateCompoundAddress(lobby, parts, 2, address, &address_size) == DP_OK && address_size == size);
	CHECK(IDirectPlayLobby_EnumAddress(lobby, count_part, address, address_size, &count) == DP_OK && count == 13);
	return 0;
}

static BOOL CALLBACK count_connection(LPCGUID provider, LPVOID connection, DWORD size, LPCDPNAME name, DWORD flags, LPVOID context)
{
	if (IsEqualGUID(provider, &DPSPGUID_TCPIP) && connection && size && name->lpszShortNameA && flags == DPCONNECTION_DIRECTPLAY)
		++*(int *)context;
	return TRUE;
}

static IDirectPlay4 *new_play(REFIID iid)
{
	IDirectPlay4 *made;
	if (CoCreateInstance(&CLSID_DirectPlay, NULL, CLSCTX_INPROC_SERVER, iid, (void **)&made) != S_OK)
		return NULL;
	return IDirectPlayX_InitializeConnection(made, address, 0) == DP_OK ? made : NULL;
}

/* ---- the session ---- */

typedef struct {
	GUID instance;
	int found;
	BOOL named;
} search;

static BOOL CALLBACK find_one(LPCDPSESSIONDESC2 about, LPDWORD timeout, DWORD flags, LPVOID context)
{
	search *const self = context;
	(void)timeout;
	if (!about || (flags & DPESC_TIMEDOUT))
		return FALSE;
	self->instance = about->guidInstance;
	self->named = !lstrcmpW(about->lpszSessionName, L"Raven") && about->dwMaxPlayers == 5 && about->dwUser1 == 11 && about->dwUser4 == 44;
	++self->found;
	return TRUE;
}

typedef struct {
	int players, far_away, named;
	DPID last;
} census;

static BOOL CALLBACK count_player(DPID id, DWORD type, LPCDPNAME name, DWORD flags, LPVOID context)
{
	census *const self = context;
	if (type == DPPLAYERTYPE_PLAYER)
		++self->players;
	self->far_away += (flags & DPENUMPLAYERS_REMOTE) != 0;
	self->named += name->lpszShortName && !lstrcmpW(name->lpszShortName, L"Ann") && !lstrcmpW(name->lpszLongName, L"Ann of Raven");
	self->last = id;
	return TRUE;
}

static IDirectPlay4 *plays[3];
static DPID players[3];
static HANDLE rings;

static int check_join(void)
{
	DPSESSIONDESC2 about = {sizeof about, DPSESSION_MIGRATEHOST | DPSESSION_KEEPALIVE};
	DPNAME ann = {sizeof ann}, bob = {sizeof bob};
	search one = {0};
	census all = {0};
	DPCAPS caps = {sizeof caps};
	DWORD size = sizeof message, count;
	int connections = 0;
	CHECK(CoCreateInstance(&CLSID_DirectPlay, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectPlay4A, (void **)&plays[0]) == S_OK);
	CHECK(IDirectPlayX_GetCaps(plays[0], &caps, 0) == DPERR_UNINITIALIZED);
	CHECK(IDirectPlayX_EnumConnections(plays[0], NULL, count_connection, &connections, 0) == DP_OK && connections == 1);
	CHECK(IDirectPlayX_InitializeConnection(plays[0], address, 0) == DP_OK);
	CHECK(IDirectPlayX_GetCaps(plays[0], &caps, DPGETCAPS_GUARANTEED) == DP_OK && caps.dwMaxBufferSize > 1000000 && (caps.dwFlags & DPCAPS_GUARANTEEDSUPPORTED));
	CHECK((plays[1] = new_play(&IID_IDirectPlay4)) && (rings = CreateEventW(NULL, FALSE, FALSE, NULL)));
	about.guidApplication = OUR_GAME;
	about.dwMaxPlayers = 5;
	about.lpszSessionNameA = (char *)"Raven";
	about.dwUser1 = 11;
	about.dwUser4 = 44;
	CHECK(IDirectPlayX_EnumSessions(plays[1], &about, LOOK, find_one, &one, 0) == DP_OK && !one.found);
	CHECK(IDirectPlayX_Open(plays[0], &about, DPOPEN_CREATE) == DP_OK);
	CHECK(IDirectPlayX_Open(plays[0], &about, DPOPEN_CREATE) == DPERR_ALREADYINITIALIZED);
	ann.lpszShortNameA = (char *)"Ann";
	ann.lpszLongNameA = (char *)"Ann of Raven";
	CHECK(IDirectPlayX_CreatePlayer(plays[0], &players[0], &ann, NULL, (void *)"first", sizeof "first", 0) == DP_OK && players[0]);
	CHECK(IDirectPlayX_EnumSessions(plays[1], &about, LOOK, find_one, &one, 0) == DP_OK && one.found == 1 && one.named);
	about.guidInstance = one.instance;
	CHECK(IDirectPlayX_Open(plays[1], &about, DPOPEN_JOIN) == DP_OK);
	CHECK(IDirectPlayX_EnumPlayers(plays[1], NULL, count_player, &all, 0) == DP_OK);
	CHECK(all.players == 1 && all.far_away == 1 && all.named == 1 && all.last == players[0]);
	CHECK(IDirectPlayX_GetPlayerData(plays[1], players[0], &message, &size, DPGET_REMOTE) == DP_OK && size == 6 && !lstrcmpA(message.text, "first"));
	bob.lpszShortName = (WCHAR *)L"Bob";
	CHECK(IDirectPlayX_CreatePlayer(plays[1], &players[1], &bob, rings, NULL, 0, 0) == DP_OK && players[1] != players[0]);
	CHECK(take_system(plays[0], players[0], DPSYS_CREATEPLAYERORGROUP) && message.created.dpId == players[1]);
	CHECK(message.created.dwPlayerType == DPPLAYERTYPE_PLAYER && !lstrcmpA(message.created.dpnName.lpszShortNameA, "Bob") && !message.created.dpnName.lpszLongNameA);
	CHECK(IDirectPlayX_GetMessageCount(plays[1], players[1], &count) == DP_OK && !count);
	size = sizeof message;
	CHECK(IDirectPlayX_GetSessionDesc(plays[1], &message, &size) == DP_OK && !lstrcmpW(((DPSESSIONDESC2 *)&message)->lpszSessionName, L"Raven"));
	CHECK(((DPSESSIONDESC2 *)&message)->dwCurrentPlayers == 2 && IsEqualGUID(&((DPSESSIONDESC2 *)&message)->guidInstance, &one.instance));
	return 0;
}
