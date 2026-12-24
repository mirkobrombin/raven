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

static int check_messages(void)
{
	DWORD index, id = 0;
	for (index = 0; index < sizeof bytes; ++index)
		bytes[index] = index * 7 + (index >> 9);
	ResetEvent(rings);
	CHECK(say(plays[0], players[0], players[1], DPSEND_GUARANTEED, "surely") == DP_OK);
	CHECK(WaitForSingleObject(rings, PATIENCE) == WAIT_OBJECT_0);
	length = 3;
	CHECK(IDirectPlayX_Receive(plays[1], &from, &to, DPRECEIVE_ALL, &message, &length) == DPERR_BUFFERTOOSMALL && length == 7);
	CHECK(take_bytes(plays[1], players[1], players[0], "surely", 7));
	CHECK(say(plays[1], players[1], players[0], DPSEND_NONGUARANTEED, "maybe") == DP_OK);
	CHECK(take_bytes(plays[0], players[0], players[1], "maybe", 6));
	CHECK(say(plays[1], players[1], DPID_ALLPLAYERS, DPSEND_GUARANTEED, "play it") == DP_OK);
	CHECK(take_bytes(plays[0], players[0], players[1], "play it", 8));
	CHECK(IDirectPlayX_Send(plays[0], players[0], players[1], 0, bytes, LONG_DATAGRAM) == DP_OK);
	CHECK(take_bytes(plays[1], players[1], players[0], bytes, LONG_DATAGRAM));
	CHECK(IDirectPlayX_Send(plays[0], players[0], players[1], DPSEND_GUARANTEED, bytes, LONG_MESSAGE) == DP_OK);
	CHECK(take_bytes(plays[1], players[1], players[0], bytes, LONG_MESSAGE));
	CHECK(say(plays[0], players[1], players[0], 0, "not mine") == DPERR_INVALIDPLAYER);
	CHECK(IDirectPlayX_SendEx(plays[1], players[1], players[0], DPSEND_GUARANTEED | DPSEND_ASYNC, (void *)"later", sizeof "later", 1, 0, &id, &id) == DPERR_PENDING && id);
	CHECK(take_bytes(plays[0], players[0], players[1], "later", 6));
	CHECK(take_system(plays[1], players[1], DPSYS_SENDCOMPLETE));
	return 0;
}

static int check_groups(void)
{
	DPNAME name = {sizeof name};
	DPCHAT chat = {sizeof chat};
	DPID group, inner;
	census all = {0};
	DWORD size = sizeof message, flags;
	name.lpszShortNameA = (char *)"Birds";
	CHECK(IDirectPlayX_CreateGroup(plays[0], &group, &name, (void *)"nest", sizeof "nest", 0) == DP_OK);
	CHECK(take_system(plays[1], players[1], DPSYS_CREATEPLAYERORGROUP) && message.created.dpId == group && message.created.dwPlayerType == DPPLAYERTYPE_GROUP);
	CHECK(!lstrcmpW(message.created.dpnName.lpszShortName, L"Birds") && message.created.dwDataSize == 5 && !lstrcmpA(message.created.lpData, "nest"));
	CHECK(IDirectPlayX_AddPlayerToGroup(plays[0], group, players[0]) == DP_OK && IDirectPlayX_AddPlayerToGroup(plays[0], group, players[1]) == DP_OK);
	CHECK(take_system(plays[1], players[1], DPSYS_ADDPLAYERTOGROUP) && take_system(plays[1], players[1], DPSYS_ADDPLAYERTOGROUP));
	CHECK(message.joined.dpIdGroup == group && message.joined.dpIdPlayer == players[1]);
	CHECK(IDirectPlayX_EnumGroupPlayers(plays[1], group, NULL, count_player, &all, 0) == DP_OK && all.players == 2 && all.far_away == 1);
	CHECK(say(plays[1], players[1], group, DPSEND_GUARANTEED, "flock") == DP_OK && take_bytes(plays[0], players[0], players[1], "flock", 6));
	/* The group is made by the other machine and goes with the one it is in. */
	CHECK(IDirectPlayX_CreateGroupInGroup(plays[1], group, &inner, NULL, NULL, 0, 0) == DP_OK && inner != group);
	CHECK(take_system(plays[0], players[0], DPSYS_CREATEPLAYERORGROUP) && message.created.dpId == inner && message.created.dpIdParent == group);
	CHECK(IDirectPlayX_GetGroupParent(plays[0], inner, &to) == DP_OK && to == group);
	chat.lpszMessage = (WCHAR *)L"caw";
	CHECK(IDirectPlayX_SendChatMessage(plays[1], players[1], players[0], DPSEND_GUARANTEED, &chat) == DP_OK);
	CHECK(take_system(plays[0], players[0], DPSYS_CHAT) && message.chat.idFromPlayer == players[1] && !lstrcmpA(message.chat.lpChat->lpszMessageA, "caw"));
	CHECK(IDirectPlayX_SetPlayerData(plays[1], players[1], (void *)"black", sizeof "black", DPSET_GUARANTEED) == DP_OK);
	CHECK(take_system(plays[0], players[0], DPSYS_SETPLAYERORGROUPDATA) && message.data.dpId == players[1] && !lstrcmpA(message.data.lpData, "black"));
	CHECK(IDirectPlayX_GetPlayerData(plays[0], players[1], &message, &size, DPGET_REMOTE) == DP_OK && size == 6);
	CHECK(IDirectPlayX_SetPlayerData(plays[0], players[1], (void *)"mine", sizeof "mine", DPSET_LOCAL) == DP_OK);
	size = sizeof message;
	CHECK(IDirectPlayX_GetPlayerData(plays[0], players[1], &message, &size, DPGET_LOCAL) == DP_OK && size == 5);
	name.lpszShortName = (WCHAR *)L"Robert";
	CHECK(IDirectPlayX_SetPlayerName(plays[1], players[1], &name, 0) == DP_OK);
	CHECK(take_system(plays[0], players[0], DPSYS_SETPLAYERORGROUPNAME) && !lstrcmpA(message.name.dpnName.lpszShortNameA, "Robert"));
	CHECK(IDirectPlayX_GetPlayerFlags(plays[0], players[0], &flags) == DP_OK && flags == DPPLAYER_LOCAL);
	CHECK(IDirectPlayX_DestroyGroup(plays[1], group) == DPERR_ACCESSDENIED && IDirectPlayX_DestroyGroup(plays[0], group) == DP_OK);
	CHECK(take_system(plays[1], players[1], DPSYS_DESTROYPLAYERORGROUP) && take_system(plays[1], players[1], DPSYS_DESTROYPLAYERORGROUP));
	return 0;
}

static int check_password(void)
{
	DPSESSIONDESC2 about = {sizeof about, DPSESSION_MIGRATEHOST | DPSESSION_KEEPALIVE | DPSESSION_PASSWORDREQUIRED};
	DPNAME cid = {sizeof cid};
	search one = {0};
	census all = {0};
	about.guidApplication = OUR_GAME;
	about.dwMaxPlayers = 5;
	about.dwUser1 = 11;
	about.dwUser4 = 44;
	about.lpszSessionNameA = (char *)"Raven";
	about.lpszPasswordA = (char *)"corvus";
	CHECK(IDirectPlayX_SetSessionDesc(plays[1], &about, 0) == DPERR_ACCESSDENIED && IDirectPlayX_SetSessionDesc(plays[0], &about, 0) == DP_OK);
	CHECK(take_system(plays[1], players[1], DPSYS_SETSESSIONDESC) && !lstrcmpW(message.session.dpDesc.lpszPassword, L"corvus"));
	CHECK((plays[2] = new_play(&IID_IDirectPlay4A)));
	about.lpszPasswordA = NULL;
	CHECK(IDirectPlayX_EnumSessions(plays[2], &about, LOOK, find_one, &one, 0) == DP_OK && !one.found);
	CHECK(IDirectPlayX_EnumSessions(plays[2], &about, LOOK, find_one, &one, DPENUMSESSIONS_PASSWORDREQUIRED) == DP_OK && one.found == 1);
	about.guidInstance = one.instance;
	about.lpszPasswordA = (char *)"pica";
	CHECK(IDirectPlayX_Open(plays[2], &about, DPOPEN_JOIN) == DPERR_INVALIDPASSWORD);
	about.lpszPasswordA = (char *)"corvus";
	CHECK(IDirectPlayX_Open(plays[2], &about, DPOPEN_JOIN) == DP_OK);
	CHECK(IDirectPlayX_EnumPlayers(plays[2], NULL, count_player, &all, 0) == DP_OK && all.players == 2);
	cid.lpszShortNameA = (char *)"Cid";
	CHECK(IDirectPlayX_CreatePlayer(plays[2], &players[2], &cid, NULL, NULL, 0, 0) == DP_OK);
	/* Both of the others learn about the player from its own machine, which only one of them told where they are. */
	CHECK(take_system(plays[0], players[0], DPSYS_CREATEPLAYERORGROUP) && message.created.dpId == players[2]);
	CHECK(take_system(plays[1], players[1], DPSYS_CREATEPLAYERORGROUP) && message.created.dpId == players[2]);
	CHECK(say(plays[1], players[1], players[2], DPSEND_GUARANTEED, "hello Cid") == DP_OK);
	CHECK(take_bytes(plays[2], players[2], players[1], "hello Cid", 10));
	return 0;
}

typedef struct {
	DWORD kind, type;
	DPID id;
	char formal[DPLONGNAMELEN], brief[DPSHORTNAMELEN];
	DWORD count;
} first_created;

/* The first version of the interface, on the same session. */
static int check_first(void)
{
	IDirectPlay *first;
	char brief[20], formal[52];
	DWORD sizes[2] = {sizeof brief, sizeof formal};
	DPNAME name = {sizeof name};
	DPID guest;
	CHECK(IDirectPlayX_QueryInterface(plays[2], &IID_IDirectPlay, (void **)&first) == S_OK);
	CHECK(IDirectPlay_GetPlayerName(first, players[0], brief, &sizes[0], formal, &sizes[1]) == DP_OK && !lstrcmpA(brief, "Ann") && !lstrcmpA(formal, "Ann of Raven"));
	name.lpszShortNameA = (char *)"Guest";
	CHECK(IDirectPlayX_CreatePlayer(plays[0], &guest, &name, NULL, NULL, 0, 0) == DP_OK);
	for (sizes[0] = 0; sizes[0] < PATIENCE / 5; ++sizes[0]) {
		length = sizeof message;
		if (IDirectPlay_Receive(first, &from, &to, DPRECEIVE_ALL, &message, &length) == DP_OK)
			break;
		Sleep(5);
	}
	CHECK(length == sizeof(first_created) && ((first_created *)&message)->id == guest && !lstrcmpA(((first_created *)&message)->brief, "Guest"));
	CHECK(IDirectPlayX_DestroyPlayer(plays[0], guest) == DP_OK);
	CHECK(take_system(plays[1], players[1], DPSYS_DESTROYPLAYERORGROUP) && message.gone.dpId == guest);
	CHECK(take_system(plays[2], players[2], DPSYS_DESTROYPLAYERORGROUP) && message.gone.dpId == guest);
	IDirectPlay_Release(first);
	return 0;
}

/* The host leaves, and the session goes on with another one. */
static int check_end(void)
{
	DWORD start = GetTickCount();
	DPCAPS caps[2] = {{sizeof *caps}, {sizeof *caps}};
	DPID more;
	IDirectPlay4 *host;
	CHECK(IDirectPlayX_Close(plays[0]) == DP_OK && !IDirectPlayX_Release(plays[0]));
	CHECK(take_system(plays[1], players[1], DPSYS_DESTROYPLAYERORGROUP) && message.gone.dpId == players[0]);
	CHECK(take_system(plays[2], players[2], DPSYS_DESTROYPLAYERORGROUP) && message.gone.dpId == players[0]);
	do {
		Sleep(10);
		CHECK(IDirectPlayX_GetCaps(plays[1], &caps[0], 0) == DP_OK && IDirectPlayX_GetCaps(plays[2], &caps[1], 0) == DP_OK);
	} while (!((caps[0].dwFlags | caps[1].dwFlags) & DPCAPS_ISHOST) && GetTickCount() - start < PATIENCE);
	CHECK(((caps[0].dwFlags ^ caps[1].dwFlags) & DPCAPS_ISHOST) == DPCAPS_ISHOST);
	host = plays[caps[1].dwFlags & DPCAPS_ISHOST ? 2 : 1];
	CHECK(take_system(host, host == plays[1] ? players[1] : players[2], DPSYS_HOST));
	/* The other one asks the new host for the ID. */
	CHECK(IDirectPlayX_CreatePlayer(host == plays[1] ? plays[2] : plays[1], &more, NULL, NULL, NULL, 0, 0) == DP_OK);
	CHECK(take_system(host, host == plays[1] ? players[1] : players[2], DPSYS_CREATEPLAYERORGROUP) && message.created.dpId == more);
	CHECK(!IDirectPlayX_Release(plays[2]));
	CHECK(take_system(plays[1], players[1], DPSYS_DESTROYPLAYERORGROUP));
	CHECK(!IDirectPlayX_Release(plays[1]));
	return 0;
}

/* ---- a game of a lobby ---- */

/* What the program does when the lobby started it: it joins, says so in the session, and leaves. */
static int play_game(void)
{
	IDirectPlay4 *play;
	DPLCONNECTION *how = (DPLCONNECTION *)&message;
	DPID player;
	length = 0;
	CHECK(IDirectPlayLobby_GetConnectionSettings(lobby, 0, NULL, &length) == DPERR_BUFFERTOOSMALL && length < sizeof message);
	CHECK(IDirectPlayLobby_GetConnectionSettings(lobby, 0, how, &length) == DP_OK);
	CHECK(IsEqualGUID(&how->lpSessionDesc->guidApplication, &OUR_GAME) && !lstrcmpA(how->lpPlayerName->lpszShortNameA, "Guest"));
	CHECK(IDirectPlayLobby_ConnectEx(lobby, 0, &IID_IDirectPlay4A, (void **)&play, NULL) == DP_OK);
	CHECK(IDirectPlayX_CreatePlayer(play, &player, how->lpPlayerName, NULL, NULL, 0, 0) == DP_OK);
	CHECK(say(play, player, DPID_ALLPLAYERS, DPSEND_GUARANTEED, "from the lobby") == DP_OK);
	CHECK(IDirectPlayLobby_SendLobbyMessage(lobby, 0, 0, (void *)"done", sizeof "done") == DP_OK);
	CHECK(IDirectPlayX_Close(play) == DP_OK && !IDirectPlayX_Release(play));
	return 0;
}

static BOOL CALLBACK find_ours(LPCDPLAPPINFO about, LPVOID context, DWORD flags)
{
	(void)flags;
	*(BOOL *)context |= IsEqualGUID(&about->guidApplication, &OUR_GAME) && !lstrcmpA(about->lpszAppNameA, "Raven DirectPlay test");
	return TRUE;
}

static int check_lobby(void)
{
	DPAPPLICATIONDESC application = {sizeof application};
	DPSESSIONDESC2 about = {sizeof about};
	DPLCONNECTION how = {sizeof how, DPLCONNECTION_JOINSESSION, &about};
	DPNAME name = {sizeof name};
	char path[MAX_PATH], *file = path, *at;
	DWORD game, flags, start;
	BOOL found = FALSE, read = FALSE, joined = FALSE, said = FALSE, ended = FALSE;
	DPID host;
	length = 0;
	CHECK(IDirectPlayLobby_GetConnectionSettings(lobby, 0, NULL, &length) == DPERR_NOTLOBBIED);
	CHECK(GetModuleFileNameA(NULL, path, sizeof path));
	for (at = path; *at; ++at)
		if (*at == '\\')
			file = at + 1;
	file[-1] = 0;
	application.lpszApplicationNameA = (char *)"Raven DirectPlay test";
	application.guidApplication = OUR_GAME;
	application.lpszFilenameA = file;
	application.lpszPathA = application.lpszCurrentDirectoryA = path;
	application.lpszCommandLineA = (char *)"game";
	CHECK(IDirectPlayLobby_RegisterApplication(lobby, 0, &application) == DP_OK);
	CHECK(IDirectPlayLobby_EnumLocalApplications(lobby, find_ours, &found, 0) == DP_OK && found);
	CHECK((plays[0] = new_play(&IID_IDirectPlay4A)));
	about.guidApplication = OUR_GAME;
	CHECK(IDirectPlayX_Open(plays[0], &about, DPOPEN_CREATE) == DP_OK && IDirectPlayX_CreatePlayer(plays[0], &host, NULL, NULL, NULL, 0, 0) == DP_OK);
	length = sizeof message;
	CHECK(IDirectPlayX_GetSessionDesc(plays[0], &message, &length) == DP_OK);
	about.guidInstance = ((DPSESSIONDESC2 *)&message)->guidInstance;
	name.lpszShortNameA = (char *)"Guest";
	how.lpPlayerName = &name;
	how.guidSP = DPSPGUID_TCPIP;
	how.lpAddress = address;
	how.dwAddressSize = address_size;
	CHECK(IDirectPlayLobby_RunApplication(lobby, 0, &game, &how, rings) == DP_OK && game);
	CHECK(take_system(plays[0], host, DPSYS_CREATEPLAYERORGROUP) && !lstrcmpA(message.created.dpnName.lpszShortNameA, "Guest"));
	from = message.created.dpId;
	CHECK(take_bytes(plays[0], host, from, "from the lobby", 15));
	CHECK(take_system(plays[0], host, DPSYS_DESTROYPLAYERORGROUP));
	for (start = GetTickCount(); !ended && GetTickCount() - start < 3 * PATIENCE;) {
		length = sizeof message;
		if (IDirectPlayLobby_ReceiveLobbyMessage(lobby, 0, game, &flags, &message, &length) != DP_OK) {
			WaitForSingleObject(rings, 500);
			continue;
		}
		read |= flags == DPLMSG_SYSTEM && message.any.dwType == DPLSYS_CONNECTIONSETTINGSREAD;
		joined |= flags == DPLMSG_SYSTEM && message.any.dwType == DPLSYS_DPLAYCONNECTSUCCEEDED;
		ended |= flags == DPLMSG_SYSTEM && message.any.dwType == DPLSYS_APPTERMINATED;
		said |= !flags && !lstrcmpA(message.text, "done");
	}
	CHECK(read && joined && said && ended);
	CHECK(IDirectPlayLobby_UnregisterApplication(lobby, 0, &OUR_GAME) == DP_OK);
	CHECK(!IDirectPlayX_Release(plays[0]));
	return 0;
}

static int run(void)
{
	const char *line = GetCommandLineA();
	int result;
	CHECK(SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED)));
	if ((result = check_address()))
		return result;
	while (*line)
		++line;
	if (!lstrcmpA(line - 5, " game"))
		return play_game();
	if ((result = check_join()) || (result = check_messages()) || (result = check_groups()) || (result = check_password()) || (result = check_first()) ||
		(result = check_end()) || (result = check_lobby()))
		return result;
	IDirectPlayLobby_Release(lobby);
	return 0;
}

int raven_entry(void)
{
	const int result = run();
	ExitProcess(result);
}
