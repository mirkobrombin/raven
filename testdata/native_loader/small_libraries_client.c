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

/* Libraries of programs older than Windows XP, and those of services nobody runs. */
static int check_older(void)
{
	static const WCHAR *const absent[] = {L"esent.dll", L"samlib.dll", L"resutils.dll", L"utildll.dll", L"regapi.dll", L"mapistub.dll", L"icmp.dll", L"coml2.dll", L"srclient.dll"};
	HDC (WINAPI *create)(void);
	HBITMAP (WINAPI *bitmap)(HDC, const BITMAPINFO *, void **);
	void *(WINAPI *pointer)(HBITMAP, BITMAPINFO *);
	BOOL (WINAPI *recommend)(BITMAPINFO *);
	HRESULT (WINAPI *translate)(const WCHAR *, DWORD, WCHAR **);
	UINT (WINAPI *say)(UINT, WCHAR *, DWORD);
	struct { BITMAPINFO info; RGBQUAD colours[255]; } format = {{{0}}};
	HMODULE library = LoadLibraryW(L"wing32.dll");
	WCHAR text[64], *address = NULL;
	void *bits = NULL;
	HBITMAP made;
	HWND window;
	HDC device;
	int index;
	CHECK(library && (create = (void *)GetProcAddress(library, "WinGCreateDC")) && (bitmap = (void *)GetProcAddress(library, "WinGCreateBitmap")) &&
		(pointer = (void *)GetProcAddress(library, "WinGGetDIBPointer")) && (recommend = (void *)GetProcAddress(library, "WinGRecommendDIBFormat")));
	CHECK(recommend(&format.info) && format.info.bmiHeader.biBitCount == 8 && (device = create()));
	format.info.bmiHeader.biWidth = 16;
	format.info.bmiHeader.biHeight = -4;
	CHECK((made = bitmap(device, &format.info, &bits)) && bits && pointer(made, NULL) == bits);
	library = LoadLibraryW(L"url.dll");
	CHECK(library && (translate = (void *)GetProcAddress(library, "TranslateURLW")));
	CHECK(translate(L"www.example.org", 0, &address) == S_OK && !lstrcmpW(address, L"http://www.example.org"));
	CHECK(translate(L"http://example.org", 1, &address) == S_FALSE && !address);
	library = LoadLibraryW(L"nddeapi.dll");
	CHECK(library && (say = (void *)GetProcAddress(library, (const char *)605)) && !say(1, text, ARRAYSIZE(text)) && *text);
	CHECK(LoadLibraryW(L"riched32.dll") && (window = CreateWindowExA(0, "RICHEDIT", "one", WS_POPUP, 0, 0, 64, 48, NULL, NULL, NULL, NULL)));
	CHECK(GetWindowTextLengthA(window) == 3 && DestroyWindow(window));
	library = LoadLibraryW(L"wmi.dll");
	CHECK(library && GetProcAddress(library, "StartTraceW") == GetProcAddress(GetModuleHandleW(L"advapi32.dll"), "StartTraceW"));
	for (index = 0; index < (int)ARRAYSIZE(absent); ++index)
		CHECK(LoadLibraryW(absent[index]));
	return 0;
}

/* Lightroom makes the list of drives that burn discs and uses it whatever the answer; the services of Acrobat do so with the unsecured apartment. */
static int check_classes(void)
{
	static const CLSID master = {0x2735412e, 0x7f64, 0x5b0f, {0x8f, 0x00, 0x5d, 0x77, 0xaf, 0xbe, 0x26, 0x1e}};
	static const IID master_iid = {0x27354130, 0x7f64, 0x5b0f, {0x8f, 0x00, 0x5d, 0x77, 0xaf, 0xbe, 0x26, 0x1e}};
	static const CLSID apartment = {0x49bd2028, 0x1523, 0x11d1, {0xad, 0x79, 0x00, 0xc0, 0x4f, 0xd8, 0xfd, 0xff}};
	static const IID apartment_iid = {0x1cfaba8c, 0x1523, 0x11d1, {0xad, 0x79, 0x00, 0xc0, 0x4f, 0xd8, 0xfd, 0xff}};
	const HMODULE ole = LoadLibraryW(L"ole32.dll");
	HRESULT (WINAPI *const begin)(void *, DWORD) = (void *)GetProcAddress(ole, "CoInitializeEx");
	HRESULT (WINAPI *const create)(REFCLSID, IUnknown *, DWORD, REFIID, void **) = (void *)GetProcAddress(ole, "CoCreateInstance");
	void (WINAPI *const end)(void) = (void *)GetProcAddress(ole, "CoUninitialize");
	struct { void **calls; } *drives = NULL, *stubs = NULL;
	LONG count = 1;
	IUnknown *stub = NULL;
	CHECK(SUCCEEDED(begin(NULL, COINIT_MULTITHREADED)));
	CHECK(create(&master, NULL, CLSCTX_INPROC_SERVER, &master_iid, (void **)&drives) == S_OK);
	CHECK(((HRESULT (WINAPI *)(void *, LONG *))drives->calls[9])(drives, &count) == S_OK && !count);
	CHECK(create(&apartment, NULL, CLSCTX_LOCAL_SERVER, &apartment_iid, (void **)&stubs) == S_OK);
	CHECK(((HRESULT (WINAPI *)(void *, IUnknown *, IUnknown **))stubs->calls[3])(stubs, (IUnknown *)drives, &stub) == S_OK && stub);
	end();
	return 0;
}

int raven_entry(void)
{
	int failed;
	if ((failed = check_lease()) || (failed = check_capture()) || (failed = check_diagnostics()) || (failed = check_secrets()) || (failed = check_older()) || (failed = check_classes()))
		return failed;
	return 0;
}
