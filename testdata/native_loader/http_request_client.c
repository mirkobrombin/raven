/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The HTTP client of scripts, WinHttp.WinHttpRequest.5.1, made by its name and called both by its methods and as a script does, against a
 * server of this program: headers both ways, bodies of text and bytes, redirects, a request that goes on beside the program and those who
 * listen to it, and what it refuses. */
#define _WIN32_WINNT 0x0601
#define COBJMACROS
#include <winsock2.h>
#include <windows.h>
#include <ole2.h>
#include <olectl.h>
#include <initguid.h>
#include <httprequest.h>

#define CHECK(condition) do { ++checks; if (!(condition)) return __LINE__; } while (0)
#define PORT 18474
#define BASE L"http://127.0.0.1:18474"
#define BEFORE_OPEN HRESULT_FROM_WIN32(12100)
#define BEFORE_SEND HRESULT_FROM_WIN32(12101)

static int checks;
static SOCKET listener;
static IWinHttpRequest *request;
static VARIANT nothing;

/* ---- the server ---- */

static int find(const char *text, const char *part)
{
	const int size = lstrlenA(part);
	for (int at = 0; text[at]; ++at)
		if (CompareStringA(LOCALE_INVARIANT, NORM_IGNORECASE, text + at, min(size, lstrlenA(text + at)), part, size) == CSTR_EQUAL)
			return at;
	return -1;
}

static void say(SOCKET peer, const char *text) { send(peer, text, lstrlenA(text), 0); }

/* The path "/echo" answers with what was sent, "/head" with a header the client had to send, "/slow" after a while, "/away" elsewhere. */
static void serve(SOCKET peer)
{
	static char heard[8192], answer[8192];
	int have = 0, end = -1, length = 0, at;
	while (end < 0 || have < end + 4 + length) {
		const int got = recv(peer, heard + have, (int)sizeof heard - 1 - have, 0);
		if (got <= 0)
			return;
		heard[have += got] = 0;
		if (end < 0 && (end = find(heard, "\r\n\r\n")) >= 0 && (at = find(heard, "\r\nContent-Length:")) >= 0 && at < end)
			for (at += 17; heard[at] == ' ' || (heard[at] >= '0' && heard[at] <= '9'); ++at)
				length = heard[at] == ' ' ? 0 : length * 10 + heard[at] - '0';
	}
	if (find(heard, " /echo") >= 0) {
		wsprintfA(answer, "HTTP/1.1 200 Fine\r\nContent-Type: text/plain; charset=utf-8\r\nX-Method: %c\r\nContent-Length: %d\r\nConnection: close\r\n\r\n", heard[0], length);
		say(peer, answer);
		send(peer, heard + end + 4, length, 0);
	} else if (find(heard, " /head") >= 0) {
		say(peer, find(heard, "\r\nX-Raven: here\r\n") >= 0 ? "HTTP/1.1 200 OK\r\nContent-Length: 3\r\nConnection: close\r\n\r\nyes" : "HTTP/1.1 400 Bad\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
	} else if (find(heard, " /away") >= 0) {
		say(peer, "HTTP/1.1 302 Found\r\nLocation: /latin?q=1\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
	} else if (find(heard, " /latin?q=1 ") >= 0) {
		say(peer, "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=iso-8859-1\r\nContent-Length: 3\r\nConnection: close\r\n\r\nper");
	} else if (find(heard, " /slow") >= 0) {
		Sleep(1500);
		say(peer, "HTTP/1.1 200 OK\r\nContent-Type: text/slow\r\nContent-Length: 4\r\nConnection: close\r\n\r\nlate");
	} else {
		say(peer, "HTTP/1.1 404 Not here\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
	}
}

static DWORD WINAPI server(void *context)
{
	SOCKET peer;
	while ((peer = accept(listener, NULL, NULL)) != INVALID_SOCKET) {
		serve(peer);
		shutdown(peer, SD_SEND);
		closesocket(peer);
	}
	return 0;
}

static BOOL start_server(void)
{
	WSADATA about;
	struct sockaddr_in address = {AF_INET, htons(PORT)};
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	return !WSAStartup(0x202, &about) && (listener = socket(AF_INET, SOCK_STREAM, 0)) != INVALID_SOCKET && !bind(listener, (const struct sockaddr *)&address, sizeof address) &&
		!listen(listener, 5) && CreateThread(NULL, 0, server, NULL, 0, NULL);
}

/* ---- helpers ---- */

static VARIANT words(const WCHAR *text)
{
	VARIANT value;
	value.vt = VT_BSTR;
	value.bstrVal = SysAllocString(text);
	return value;
}

static HRESULT open(const WCHAR *method, const WCHAR *url, BOOL beside)
{
	VARIANT asynchronous;
	asynchronous.vt = VT_BOOL;
	asynchronous.boolVal = beside ? VARIANT_TRUE : VARIANT_FALSE;
	return IWinHttpRequest_Open(request, SysAllocString(method), SysAllocString(url), asynchronous);
}

static BOOL answers(LONG status, const WCHAR *text)
{
	LONG code;
	BSTR body;
	return !IWinHttpRequest_get_Status(request, &code) && code == status && !IWinHttpRequest_get_ResponseText(request, &body) && !lstrcmpW(body, text);
}

/* ---- by its methods ---- */

static int by_methods(void)
{
	LONG code;
	BSTR text;
	VARIANT value;
	CHECK(IWinHttpRequest_get_Status(request, &code) == BEFORE_SEND);
	CHECK(IWinHttpRequest_Send(request, nothing) == BEFORE_OPEN);
	CHECK(IWinHttpRequest_SetRequestHeader(request, SysAllocString(L"X-Raven"), SysAllocString(L"here")) == BEFORE_OPEN);
	CHECK(FAILED(open(L"GET", L"not an address", FALSE)));
	CHECK(!open(L"get", BASE L"/head", FALSE));
	CHECK(!IWinHttpRequest_SetRequestHeader(request, SysAllocString(L"X-Raven"), SysAllocString(L"here")));
	CHECK(IWinHttpRequest_get_ResponseText(request, &text) == BEFORE_SEND);
	CHECK(!IWinHttpRequest_Send(request, nothing) && answers(200, L"yes"));
	CHECK(!open(L"POST", BASE L"/echo", FALSE) && !IWinHttpRequest_Send(request, words(L"perch\x00e9 no")) && answers(200, L"perch\x00e9 no"));
	CHECK(!IWinHttpRequest_GetResponseHeader(request, SysAllocString(L"X-Method"), &text) && !lstrcmpW(text, L"P"));
	CHECK(IWinHttpRequest_GetResponseHeader(request, SysAllocString(L"X-None"), &text) == HRESULT_FROM_WIN32(12150));
	CHECK(!IWinHttpRequest_get_StatusText(request, &text) && !lstrcmpW(text, L"Fine"));
	/* The text is ten bytes, and the first is a letter. */
	CHECK(!IWinHttpRequest_get_ResponseBody(request, &value) && value.vt == (VT_ARRAY | VT_UI1) && value.parray->rgsabound[0].cElements == 10 && *(BYTE *)value.parray->pvData == 'p');
	CHECK(!open(L"PUT", BASE L"/echo", FALSE) && !IWinHttpRequest_Send(request, value) && answers(200, L"perch\x00e9 no"));
	CHECK(!open(L"GET", BASE L"/away", FALSE) && !IWinHttpRequest_Send(request, nothing) && answers(200, L"per"));
	value.vt = VT_BOOL;
	value.boolVal = VARIANT_FALSE;
	CHECK(!IWinHttpRequest_put_Option(request, WinHttpRequestOption_EnableRedirects, value));
	CHECK(!open(L"GET", BASE L"/away", FALSE) && !IWinHttpRequest_Send(request, nothing) && answers(302, L""));
	CHECK(!IWinHttpRequest_get_Option(request, WinHttpRequestOption_UserAgentString, &value) && value.vt == VT_BSTR && value.bstrVal[0] == L'M');
	CHECK(!open(L"GET", L"http://127.0.0.1:9/", FALSE) && IWinHttpRequest_Send(request, nothing) == HRESULT_FROM_WIN32(12029));
	return 0;
}

/* ---- as a script ---- */

static HRESULT say_name(const WCHAR *name, WORD kind, VARIANT *arguments, UINT count, VARIANT *out)
{
	DISPID id, put = DISPID_PROPERTYPUT;
	DISPPARAMS given = {arguments, kind == DISPATCH_PROPERTYPUT ? &put : NULL, count, kind == DISPATCH_PROPERTYPUT};
	WCHAR *const names = (WCHAR *)name;
	const HRESULT status = IDispatch_GetIDsOfNames((IDispatch *)request, &IID_NULL, (WCHAR **)&names, 1, 0, &id);
	VariantInit(out);
	return status ? status : IDispatch_Invoke((IDispatch *)request, id, &IID_NULL, 0, kind, &given, out, NULL, NULL);
}

static int as_script(void)
{
	VARIANT arguments[2], out;
	arguments[1] = words(L"GET");
	arguments[0] = words(BASE L"/latin?q=1");
	CHECK(!say_name(L"open", DISPATCH_METHOD, arguments, 2, &out));
	CHECK(!say_name(L"send", DISPATCH_METHOD, NULL, 0, &out));
	CHECK(!say_name(L"STATUS", DISPATCH_PROPERTYGET | DISPATCH_METHOD, NULL, 0, &out) && out.vt == VT_I4 && out.lVal == 200);
	CHECK(!say_name(L"ResponseText", DISPATCH_PROPERTYGET, NULL, 0, &out) && out.vt == VT_BSTR && !lstrcmpW(out.bstrVal, L"per"));
	arguments[1].vt = VT_I2;
	arguments[1].iVal = 0;
	arguments[0] = words(L"Raven script");
	CHECK(!say_name(L"Option", DISPATCH_PROPERTYPUT, arguments, 2, &out));
	CHECK(!say_name(L"Option", DISPATCH_PROPERTYGET, arguments + 1, 1, &out) && out.vt == VT_BSTR && !lstrcmpW(out.bstrVal, L"Raven script"));
	CHECK(say_name(L"nowhere", DISPATCH_METHOD, NULL, 0, &out) == DISP_E_UNKNOWNNAME);
	return 0;
}

/* ---- beside the program ---- */

DEFINE_GUID(IID_Events, 0xf97f4e15, 0xb787, 0x4212, 0x80, 0xd1, 0xd3, 0x80, 0xcb, 0xbf, 0x98, 0x2e);

static LONG started, bytes, finished;
static DWORD told_on;

static HRESULT WINAPI events_query(void *self, REFIID riid, void **out)
{
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_Events) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI events_count(void *self) { return 2; }

static void WINAPI events_start(void *self, LONG status, BSTR kind)
{
	started = status + (lstrcmpW(kind, L"text/slow") ? 1 : 0);
	told_on = GetCurrentThreadId();
}

static void WINAPI events_data(void *self, SAFEARRAY **data) { bytes += (LONG)(*data)->rgsabound[0].cElements; }
static void WINAPI events_finished(void *self) { ++finished; }
static void WINAPI events_error(void *self, LONG number, BSTR text) { finished = -number; }

static int beside(void)
{
	static void *const methods[] = {events_query, events_count, events_count, events_start, events_data, events_finished, events_error}, *const *listening = methods;
	IConnectionPointContainer *container;
	IConnectionPoint *point;
	VARIANT patience;
	VARIANT_BOOL come = VARIANT_TRUE;
	DWORD cookie;
	LONG code;
	CHECK(!IWinHttpRequest_QueryInterface(request, &IID_IConnectionPointContainer, (void **)&container) && !IConnectionPointContainer_FindConnectionPoint(container, &IID_Events, &point));
	CHECK(!IConnectionPoint_Advise(point, (IUnknown *)&listening, &cookie));
	CHECK(!open(L"GET", BASE L"/slow", TRUE) && !IWinHttpRequest_Send(request, nothing));
	CHECK(IWinHttpRequest_get_Status(request, &code) == E_PENDING);
	patience.vt = VT_I4;
	patience.lVal = 0;
	CHECK(!IWinHttpRequest_WaitForResponse(request, patience, &come) && come == VARIANT_FALSE);
	patience.lVal = 20;
	CHECK(!IWinHttpRequest_WaitForResponse(request, patience, &come) && come == VARIANT_TRUE && answers(200, L"late"));
	CHECK(started == 200 && bytes == 4 && finished == 1 && told_on == GetCurrentThreadId());
	/* One given up says nothing more. */
	CHECK(!open(L"GET", BASE L"/slow", TRUE) && !IWinHttpRequest_Send(request, nothing) && !IWinHttpRequest_Abort(request) && finished == 1);
	CHECK(!IConnectionPoint_Unadvise(point, cookie) && IConnectionPoint_Unadvise(point, cookie) == CONNECT_E_NOCONNECTION);
	IConnectionPoint_Release(point);
	IConnectionPointContainer_Release(container);
	return 0;
}

int raven_entry(void)
{
	char text[64];
	CLSID class;
	DWORD written;
	int failed = 0;
	CoInitialize(NULL);
	nothing.vt = VT_ERROR;
	nothing.scode = DISP_E_PARAMNOTFOUND;
	if (!start_server())
		failed = __LINE__;
	else if (CLSIDFromProgID(L"WinHttp.WinHttpRequest.5.1", &class) || CoCreateInstance(&class, NULL, CLSCTX_INPROC_SERVER, &IID_IWinHttpRequest, (void **)&request))
		failed = __LINE__;
	if (!failed)
		failed = by_methods();
	if (!failed)
		failed = as_script();
	if (!failed)
		failed = beside();
	if (!failed && IWinHttpRequest_Release(request))
		failed = __LINE__;
	wsprintfA(text, failed ? "FAIL at line %d\n" : "%d checks passed\n", failed ? failed : checks);
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, (DWORD)lstrlenA(text), &written, NULL);
	ExitProcess(failed != 0);
}
