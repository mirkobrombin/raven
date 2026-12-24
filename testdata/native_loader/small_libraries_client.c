#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <dhcpcsdk.h>
#include <mmsystem.h>
#include <vfw.h>

/* The small system libraries for what the machine has or lacks: the options of a DHCP lease, capture windows without a camera, network
 * diagnostics, trace events, and the functions of advapi32.dll in cryptbase.dll. The exit code is the line of the first check that failed. */
#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static BYTE room[32768];

static int check_lease(void)
{
	static WCHAR nowhere[] = L"{00000000-0000-0000-0000-000000000000}";
	DWORD (WINAPI *start)(LPDWORD);
	DWORD (WINAPI *ask)(DWORD, LPVOID, LPWSTR, LPDHCPCAPI_CLASSID, DHCPCAPI_PARAMS_ARRAY, DHCPCAPI_PARAMS_ARRAY, LPBYTE, LPDWORD, LPWSTR);
	HMODULE library = LoadLibraryW(L"dhcpcsvc.dll");
	IP_ADAPTER_ADDRESSES *const list = (IP_ADAPTER_ADDRESSES *)room;
	DHCPCAPI_PARAMS option = {0, OPTION_SUBNET_MASK};
	DHCPCAPI_PARAMS_ARRAY none = {0, NULL}, wanted = {1, &option};
	WCHAR name[128];
	BYTE answer[64];
	DWORD version = 0, size = sizeof answer;
	ULONG length = sizeof room;
	CHECK(library && (start = (void *)GetProcAddress(library, "DhcpCApiInitialize")) && (ask = (void *)GetProcAddress(library, "DhcpRequestParams")));
	CHECK(start(&version) == ERROR_SUCCESS && version);
	CHECK(ask(DHCPCAPI_REQUEST_SYNCHRONOUS, NULL, NULL, NULL, none, wanted, answer, &size, NULL) == ERROR_INVALID_PARAMETER);
	CHECK(ask(DHCPCAPI_REQUEST_SYNCHRONOUS, NULL, nowhere, NULL, none, wanted, answer, &size, NULL) == ERROR_FILE_NOT_FOUND);
	if (GetAdaptersAddresses(AF_INET, 0, NULL, list, &length) || !list->FirstUnicastAddress)
		return 0;
	CHECK(MultiByteToWideChar(CP_ACP, 0, list->AdapterName, -1, name, ARRAYSIZE(name)));
	size = 1;
	CHECK(ask(DHCPCAPI_REQUEST_SYNCHRONOUS, NULL, name, NULL, none, wanted, answer, &size, NULL) == ERROR_MORE_DATA && size == 4);
	CHECK(ask(DHCPCAPI_REQUEST_SYNCHRONOUS, NULL, name, NULL, none, wanted, answer, &size, NULL) == ERROR_SUCCESS);
	CHECK(size == 4 && option.nBytesData == 4 && option.Data == answer);
	CHECK(list->FirstUnicastAddress->OnLinkPrefixLength < 8 || answer[0] == 255);
	return 0;
}

static int check_capture(void)
{
	HWND (WINAPI *create)(LPCWSTR, DWORD, int, int, int, int, HWND, int);
	BOOL (WINAPI *describe)(UINT, LPWSTR, int, LPWSTR, int);
	HMODULE library = LoadLibraryW(L"avicap32.dll");
	WCHAR name[80] = L"x", version[80] = L"x";
	HWND window;
	CHECK(library && (create = (void *)GetProcAddress(library, "capCreateCaptureWindowW")) && (describe = (void *)GetProcAddress(library, "capGetDriverDescriptionW")));
	CHECK(!describe(0, name, ARRAYSIZE(name), version, ARRAYSIZE(version)) && !*name && !*version);
	CHECK((window = create(L"camera", WS_POPUP, 0, 0, 64, 48, NULL, 0)));
	CHECK(!SendMessageW(window, WM_CAP_DRIVER_CONNECT, 0, 0));
	CHECK(SendMessageW(window, WM_CAP_SET_USER_DATA, 0, 1234) && SendMessageW(window, WM_CAP_GET_USER_DATA, 0, 0) == 1234);
	CHECK(GetWindowTextW(window, name, ARRAYSIZE(name)) == 6 && DestroyWindow(window));
	return 0;
}

static int check_diagnostics(void)
{
	HRESULT (WINAPI *open)(LPCWSTR, void **);
	HRESULT (WINAPI *close)(void *);
	ULONG (WINAPI *providers)(void *, ULONG *);
	HMODULE network = LoadLibraryW(L"ndfapi.dll"), traces = LoadLibraryW(L"tdh.dll");
	void *incident = room;
	ULONG size = 0, counts[2] = {7, 7};
	CHECK(network && (open = (void *)GetProcAddress(network, "NdfCreateWebIncident")) && (close = (void *)GetProcAddress(network, "NdfCloseIncident")));
	CHECK(FAILED(open(L"http://localhost/", &incident)) && !incident && close(NULL) == S_OK);
	CHECK(traces && (providers = (void *)GetProcAddress(traces, "TdhEnumerateProviders")));
	CHECK(providers(NULL, &size) == ERROR_INSUFFICIENT_BUFFER && size == sizeof counts);
	CHECK(providers(counts, &size) == ERROR_SUCCESS && !counts[0]);
	return 0;
}

static int check_secrets(void)
{
	BOOLEAN (WINAPI *random)(void *, ULONG);
	LONG (WINAPI *hide)(void *, ULONG, ULONG);
	LONG (WINAPI *show)(void *, ULONG, ULONG);
	HMODULE library = LoadLibraryW(L"cryptbase.dll");
	BYTE bytes[16] = {0}, kept[16];
	int index, same = 0;
	CHECK(library && (random = (void *)GetProcAddress(library, "SystemFunction036")) && (hide = (void *)GetProcAddress(library, "SystemFunction040")) &&
		(show = (void *)GetProcAddress(library, "SystemFunction041")));
	CHECK(random(bytes, sizeof bytes));
	for (index = 0; index < 16; ++index)
		kept[index] = bytes[index];
	CHECK(hide(bytes, sizeof bytes, 0) == 0);
	for (index = 0; index < 16; ++index)
		same += bytes[index] == kept[index];
	CHECK(same < 16 && show(bytes, sizeof bytes, 0) == 0);
	for (index = 0; index < 16; ++index)
		CHECK(bytes[index] == kept[index]);
	return 0;
}

int raven_entry(void)
{
	int failed;
	if ((failed = check_lease()) || (failed = check_capture()) || (failed = check_diagnostics()) || (failed = check_secrets()))
		return failed;
	return 0;
}
