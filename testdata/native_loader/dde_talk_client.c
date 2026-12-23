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

static BOOL request_is(HCONV conversation, HSZ what, const char *wanted)
{
	char text[32] = "";
	HDDEDATA data = DdeClientTransaction(NULL, 0, conversation, what, CF_TEXT, XTYP_REQUEST, 5000, NULL);
	const DWORD size = DdeGetData(data, NULL, 0, 0);
	DdeGetData(data, (BYTE *)text, sizeof text, 0);
	return data && DdeFreeDataHandle(data) && !DdeFreeDataHandle(data) && size == (DWORD)lstrlenA(wanted) + 1 && !lstrcmpA(text, wanted);
}

static int talk_to_itself(void)
{
	HCONV conversation;
	HCONVLIST list;
	CONVINFO info = {sizeof info};
	DWORD status = 0, number = 0, size;
	HDDEDATA data;
	CHECK(!DdeInitializeA(&server, serve, APPCLASS_STANDARD, 0) && !DdeInitializeA(&client, ask, APPCMD_CLIENTONLY, 0));
	service = DdeCreateStringHandleA(server, "RavenTalk", CP_WINANSI);
	topic = DdeCreateStringHandleA(server, "Words", CP_WINANSI);
	item = DdeCreateStringHandleA(server, "Word", CP_WINANSI);
	note = DdeCreateStringHandleA(server, "Note", CP_WINANSI);
	CHECK(!DdeConnect(client, service, topic, NULL) && DdeGetLastError(client) == DMLERR_NO_CONV_ESTABLISHED && !connected);
	CHECK(DdeNameService(server, service, NULL, DNS_REGISTER) && registered == 1);
	conversation = DdeConnect(client, service, topic, NULL);
	CHECK(conversation && connected == 1 && confirmed == 1);
	CHECK(DdeQueryConvInfo(conversation, QID_SYNC, &info) == sizeof info && info.hszTopic == topic && info.hszSvcPartner == service &&
		(info.wStatus & (ST_CONNECTED | ST_CLIENT)) == (ST_CONNECTED | ST_CLIENT) && info.hConvPartner && info.wConvst == XST_CONNECTED);

	CHECK(request_is(conversation, item, "first"));
	CHECK(!DdeClientTransaction(NULL, 0, conversation, note, CF_TEXT, XTYP_REQUEST, 5000, NULL) && DdeGetLastError(client) == DMLERR_NOTPROCESSED);
	CHECK(DdeClientTransaction((BYTE *)"second", 7, conversation, item, CF_TEXT, XTYP_POKE, 5000, &status) && status == DDE_FACK);
	CHECK(request_is(conversation, item, "second"));
	CHECK(DdeClientTransaction((BYTE *)"[open]", 7, conversation, NULL, 0, XTYP_EXECUTE, 5000, NULL) && !lstrcmpA(executed, "[open]"));
	CHECK(!DdeClientTransaction((BYTE *)"[busy]", 7, conversation, NULL, 0, XTYP_EXECUTE, 5000, NULL) && DdeGetLastError(client) == DMLERR_BUSY);

	/* Links: one that brings its data, one that tells of a change. */
	CHECK(DdeClientTransaction(NULL, 0, conversation, item, CF_TEXT, XTYP_ADVSTART | XTYPF_ACKREQ, 5000, NULL) && started == 1);
	CHECK(DdeClientTransaction(NULL, 0, conversation, note, CF_TEXT, XTYP_ADVSTART | XTYPF_NODATA, 5000, NULL) && started == 2);
	CHECK(DdePostAdvise(server, topic, item) && DdePostAdvise(server, topic, note));
	pump(100);
	CHECK(!lstrcmpA(updates, "second;") && changes == 1);
	lstrcpyA(value, "third");
	CHECK(DdePostAdvise(server, NULL, NULL));
	pump(100);
	CHECK(!lstrcmpA(updates, "second;third;") && changes == 2);
	CHECK(DdeClientTransaction(NULL, 0, conversation, item, CF_TEXT, XTYP_ADVSTOP, 5000, NULL) && stopped == 1);
	CHECK(DdePostAdvise(server, topic, item));
	pump(50);
	CHECK(!lstrcmpA(updates, "second;third;"));

	/* A transaction that reports back, and one the server puts off until its callback is on again. */
	CHECK(DdeClientTransaction(NULL, 0, conversation, item, CF_TEXT, XTYP_REQUEST, TIMEOUT_ASYNC, &number) && number);
	pump(100);
	CHECK(completed == number && !lstrcmpA(completion, "third"));
	block = TRUE;
	completed = 0;
	CHECK(DdeClientTransaction(NULL, 0, conversation, item, CF_TEXT, XTYP_REQUEST, TIMEOUT_ASYNC, &number));
	pump(100);
	CHECK(!completed && DdeEnableCallback(server, NULL, EC_QUERYWAITING) && DdeEnableCallback(server, NULL, EC_ENABLEALL));
	pump(100);
	CHECK(completed == number);

	/* Data handles of the program's own. */
	data = DdeCreateDataHandle(client, (BYTE *)"abc", 3, 0, item, CF_TEXT, HDATA_APPOWNED);
	CHECK(data && DdeAddData(data, (BYTE *)"def", 4, 3) == data && DdeAccessData(data, &size) && size == 7 && DdeUnaccessData(data));
	CHECK(DdeClientTransaction((BYTE *)data, (DWORD)-1, conversation, item, CF_TEXT, XTYP_POKE, 5000, NULL) && !lstrcmpA(value, "abcdef"));
	CHECK(DdeFreeDataHandle(data));

	CHECK(DdeDisconnect(conversation) && !DdeDisconnect(conversation));
	pump(100);
	CHECK(disconnected == 1);
	/* Names left open: the server lists what it has. */
	list = DdeConnectList(client, NULL, NULL, NULL, NULL);
	conversation = DdeQueryNextServer(list, NULL);
	CHECK(list && conversation && !DdeQueryNextServer(list, conversation) && request_is(conversation, item, "abcdef"));
	CHECK(DdeDisconnectList(list) && !DdeQueryNextServer(list, NULL));
	pump(100);
	CHECK(disconnected == 2);
	CHECK(DdeUninitialize(client) && DdeUninitialize(server));
	return 0;
}

/* ---- two processes ---- */

static UINT hello;
static int greeted;
static WPARAM greeting;

static LRESULT CALLBACK hear(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == hello && hello) {
		++greeted;
		greeting = wparam;
		return 0;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

/* The other process: a server until it is told to end, which it answers with a broadcast. */
static int run_server(void)
{
	const DWORD began = GetTickCount();
	int greetings = 0;
	/* Names of its own first, so that numbers counted by each process alone would differ. */
	RegisterWindowMessageW(L"RavenTalkOther1");
	RegisterWindowMessageW(L"RavenTalkOther2");
	hello = RegisterWindowMessageW(L"RavenTalkHello");
	CHECK(!DdeInitializeA(&server, serve, APPCLASS_STANDARD, 0));
	service = DdeCreateStringHandleA(server, "RavenFar", CP_WINANSI);
	topic = DdeCreateStringHandleA(server, "Words", CP_WINANSI);
	item = DdeCreateStringHandleA(server, "Word", CP_WINANSI);
	CHECK(DdeNameService(server, service, NULL, DNS_REGISTER));
	while (lstrcmpA(executed, "[quit]") && GetTickCount() - began < 20000)
		pump(10);
	greetings = PostMessageW(HWND_BROADCAST, hello, GlobalFindAtomW(L"RavenTalkAtom"), 0);
	pump(200);
	DdeUninitialize(server);
	return greetings ? 0 : __LINE__;
}

static int talk_to_another(void)
{
	WNDCLASSW class = {0};
	WCHAR path[MAX_PATH], line[MAX_PATH + 16];
	STARTUPINFOW startup = {sizeof startup};
	PROCESS_INFORMATION process;
	const DWORD began = GetTickCount();
	const ATOM atom = GlobalAddAtomW(L"RavenTalkAtom");
	DWORD code = 1;
	HCONV conversation = NULL;
	hello = RegisterWindowMessageW(L"RavenTalkHello");
	class.lpfnWndProc = hear;
	class.lpszClassName = L"RavenTalkListener";
	CHECK(hello && atom && RegisterClassW(&class) && CreateWindowExW(0, L"RavenTalkListener", NULL, WS_POPUP, 0, 0, 0, 0, NULL, NULL, NULL, NULL));
	GetModuleFileNameW(NULL, path, MAX_PATH);
	wsprintfW(line, L"\"%s\" server", path);
	CHECK(CreateProcessW(path, line, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process));
	/* The identifier of an instance that ended would ask for that one again. */
	client = 0;
	CHECK(!DdeInitializeA(&client, ask, APPCMD_CLIENTONLY, 0));
	service = DdeCreateStringHandleA(client, "RavenFar", CP_WINANSI);
	topic = DdeCreateStringHandleA(client, "Words", CP_WINANSI);
	item = DdeCreateStringHandleA(client, "Word", CP_WINANSI);
	while (!conversation && GetTickCount() - began < 15000) {
		conversation = DdeConnect(client, service, topic, NULL);
		pump(20);
	}
	CHECK(conversation);
	CHECK(request_is(conversation, item, "first"));
	CHECK(DdeClientTransaction((BYTE *)"far", 4, conversation, item, CF_TEXT, XTYP_POKE, 5000, NULL) && request_is(conversation, item, "far"));
	updates[0] = 0;
	CHECK(DdeClientTransaction((BYTE *)"[quit]", 7, conversation, NULL, 0, XTYP_EXECUTE, 5000, NULL));
	while ((!greeted || WaitForSingleObject(process.hProcess, 0)) && GetTickCount() - began < 25000)
		pump(20);
	CHECK(greeted == 1 && greeting == atom);
	CHECK(GetExitCodeProcess(process.hProcess, &code) && code == 0);
	GlobalDeleteAtom(atom);
	CHECK(!GlobalFindAtomW(L"RavenTalkAtom"));
	DdeUninitialize(client);
	return 0;
}

int raven_entry(void)
{
	const WCHAR *line = GetCommandLineW();
	const int length = lstrlenW(line);
	int failed;
	if (length > 7 && !lstrcmpW(line + length - 7, L" server"))
		ExitProcess(run_server());
	failed = talk_to_itself();
	return failed ? failed : talk_to_another();
}
