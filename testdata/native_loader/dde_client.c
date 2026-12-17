/* A DDE server's start as wxWidgets programs make it (Tenacity's single-instance check, issue #294): an instance of the DDEML, string
   handles for the service and topic names, and the service name registered and unregistered; a client-only instance may not register
   one. The exit code names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ddeml.h>

static HDDEDATA CALLBACK callback(UINT type, UINT format, HCONV conversation, HSZ first, HSZ second, HDDEDATA data, ULONG_PTR one,
	ULONG_PTR two)
{
	return NULL;
}

int raven_entry(void)
{
	DWORD server = 0, client = 0, unknown = 0x7171;
	if (DdeInitializeW(&server, callback, APPCLASS_STANDARD, 0) != DMLERR_NO_ERROR || !server)
		return 1;
	if (DdeInitializeA(&client, callback, APPCMD_CLIENTONLY, 0) != DMLERR_NO_ERROR || !client || client == server)
		return 2;
	if (DdeInitializeW(&unknown, callback, APPCLASS_STANDARD, 0) != DMLERR_INVALIDPARAMETER)
		return 3;
	if (DdeInitializeA(&client, callback, APPCMD_CLIENTONLY | CBF_FAIL_ALLSVRXACTIONS, 0) != DMLERR_NO_ERROR)
		return 4;

	/* Equal strings in any case share a handle, which keeps the case it was made with. */
	const HSZ service = DdeCreateStringHandleW(server, L"Tenacity", CP_WINUNICODE);
	const HSZ again = DdeCreateStringHandleW(server, L"TENACITY", CP_WINUNICODE);
	const HSZ topic = DdeCreateStringHandleA(server, "System", CP_WINANSI);
	if (!service || again != service || !topic || topic == service)
		return 5;
	if (DdeCmpStringHandles(service, again) != 0 || DdeCmpStringHandles(NULL, topic) != -1 || DdeCmpStringHandles(topic, NULL) != 1)
		return 6;
	WCHAR wide[32];
	char narrow[32];
	if (DdeQueryStringW(server, service, NULL, 0, CP_WINUNICODE) != 8 || DdeQueryStringW(server, service, wide, 32, CP_WINUNICODE) != 8 ||
		lstrcmpW(wide, L"Tenacity"))
		return 7;
	if (DdeQueryStringW(server, service, wide, 5, CP_WINUNICODE) != 4 || lstrcmpW(wide, L"Tena"))
		return 8;
	if (DdeQueryStringA(server, topic, narrow, 32, CP_WINANSI) != 6 || lstrcmpA(narrow, "System") ||
		DdeQueryStringA(server, service, narrow, 32, CP_WINANSI) != 8 || lstrcmpA(narrow, "Tenacity"))
		return 9;

	/* The server registers its name and frees its handles, as wxDDEServer::Create does; the name service keeps the handle, so the name
	   made again to unregister it is the same one. */
	if (!DdeNameService(server, service, NULL, DNS_REGISTER))
		return 10;
	if (!DdeFreeStringHandle(server, again) || !DdeFreeStringHandle(server, service))
		return 11;
	if (DdeCreateStringHandleW(server, L"tenacity", CP_WINUNICODE) != service)
		return 12;
	if (!DdeNameService(server, service, NULL, DNS_UNREGISTER) || !DdeFreeStringHandle(server, service))
		return 13;
	if (DdeQueryStringW(server, service, NULL, 0, CP_WINUNICODE) != 0 || DdeFreeStringHandle(server, service))
		return 14;
	if (!DdeKeepStringHandle(server, topic) || !DdeFreeStringHandle(server, topic) || DdeQueryStringA(server, topic, NULL, 0, CP_WINANSI) != 6)
		return 15;

	/* A client-only instance may not be a server; the error is reported once. */
	const HSZ name = DdeCreateStringHandleA(client, "Client", CP_WINANSI);
	if (!name || DdeNameService(client, name, NULL, DNS_REGISTER) || DdeGetLastError(client) != DMLERR_DLL_USAGE ||
		DdeGetLastError(client) != DMLERR_NO_ERROR)
		return 16;
	if (DdeGetLastError(server) != DMLERR_NO_ERROR)
		return 17;

	/* An instance that ended takes its handles with it and serves nothing more. */
	if (!DdeUninitialize(client) || DdeUninitialize(client) || DdeCreateStringHandleA(client, "Client", CP_WINANSI))
		return 18;
	if (!DdeUninitialize(server) || DdeQueryStringA(server, topic, NULL, 0, CP_WINANSI) != 0)
		return 19;
	return 0;
}
