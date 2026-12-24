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
