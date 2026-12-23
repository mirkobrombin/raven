/* Conversations of the DDE Management Library: a server and a client in one thread, with requests, pokes, commands, links that send their
 * data and links that only tell of changes, transactions that are waited for and ones that report back, and lists; then a server in a
 * second process, which finds the same numbers for registered messages and global atoms and hears a broadcast. Returns 0, or the line of
 * the check that failed. */
#include <windows.h>
#include <ddeml.h>
#include <dde.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)
#define ATOM_OF(string) ((ULONG_PTR)(string))

static DWORD server, client;
static HSZ service, topic, item, note;
static char value[32] = "first";
static int connected, confirmed, disconnected, started, stopped, registered;
static char updates[64], executed[64];
static int changes;
static DWORD completed;
static char completion[32];
static BOOL block;

static HDDEDATA CALLBACK serve(UINT type, UINT format, HCONV conversation, HSZ first, HSZ second, HDDEDATA data, ULONG_PTR one, ULONG_PTR two)
{
	static HSZPAIR pairs[2];
	switch (type) {
	case XTYP_CONNECT:
		++connected;
		return (HDDEDATA)(ULONG_PTR)(first == topic && second == service);
	case XTYP_WILDCONNECT:
		pairs[0].hszSvc = service;
		pairs[0].hszTopic = topic;
		return DdeCreateDataHandle(server, (BYTE *)pairs, sizeof pairs, 0, NULL, 0, 0);
	case XTYP_CONNECT_CONFIRM:
		++confirmed;
		return NULL;
	case XTYP_DISCONNECT:
		++disconnected;
		return NULL;
	case XTYP_REQUEST:
	case XTYP_ADVREQ:
		if (block) {
			block = FALSE;
			return CBR_BLOCK;
		}
		return second == item && format == CF_TEXT ? DdeCreateDataHandle(server, (BYTE *)value, lstrlenA(value) + 1, 0, item, CF_TEXT, 0) : NULL;
	case XTYP_POKE:
		if (second != item || DdeGetData(data, (BYTE *)value, sizeof value, 0) == 0)
			return DDE_FNOTPROCESSED;
		return (HDDEDATA)DDE_FACK;
	case XTYP_EXECUTE:
		DdeGetData(data, (BYTE *)executed, sizeof executed, 0);
		return (HDDEDATA)(ULONG_PTR)(lstrcmpA(executed, "[busy]") ? DDE_FACK : DDE_FBUSY);
	case XTYP_ADVSTART:
		++started;
		return (HDDEDATA)TRUE;
	case XTYP_ADVSTOP:
		++stopped;
		return NULL;
	}
	return NULL;
}

static HDDEDATA CALLBACK ask(UINT type, UINT format, HCONV conversation, HSZ first, HSZ second, HDDEDATA data, ULONG_PTR one, ULONG_PTR two)
{
	char text[32] = "";
	switch (type) {
	case XTYP_REGISTER:
		registered += first == service && second != service;
		break;
	case XTYP_ADVDATA:
		if (data) {
			DdeGetData(data, (BYTE *)text, sizeof text, 0);
			lstrcatA(updates, text);
			lstrcatA(updates, ";");
		} else {
			++changes;
		}
		return (HDDEDATA)DDE_FACK;
	case XTYP_XACT_COMPLETE:
		completed = (DWORD)one;
		if (data)
			DdeGetData(data, (BYTE *)completion, sizeof completion, 0);
		break;
	}
	return NULL;
}

static void pump(DWORD time)
{
	const DWORD began = GetTickCount();
	MSG message;
	do {
		while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
			DispatchMessageW(&message);
		MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
	} while (GetTickCount() - began < time);
}
