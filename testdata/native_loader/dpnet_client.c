/* Sessions of DirectPlay 8 on one machine: addresses, finding and joining, a wrong password, players and groups, short and long messages, one that
 * is answered when it was dealt with, the host that leaves, and a server with a client. Then a lobby starts this program again as a game, and the
 * two talk. The exit code is the line of the first check that failed; the game gives its own as a message. */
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

enum { PATIENCE = 12000, PORT = 2345, LONG_MESSAGE = 100000, MOST_EVENTS = 64 };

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
