#include <winsock2.h>
#include <windows.h>
#include <objbase.h>
#include <mediaobj.h>

/* The small libraries of the system: every function that a library passes on is there, and those for devices, disks and networks a machine
 * does not have say so the way programs expect. The exit code is the line of the first check that failed. */
#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)
#define FUNCTION(result, name, ...) result (WINAPI *name)(__VA_ARGS__) = (void *)GetProcAddress(library, #name)

/* The place in the source is not enough to know which of many names failed. */
static void tell(const char *what, const char *name)
{
	const HANDLE out = GetStdHandle(STD_ERROR_HANDLE);
	DWORD done;
	WriteFile(out, what, lstrlenA(what), &done, NULL);
	WriteFile(out, " ", 1, &done, NULL);
	WriteFile(out, name, lstrlenA(name), &done, NULL);
	WriteFile(out, "\n", 1, &done, NULL);
}

static int check_names(void)
{
	static const char *const libraries[] = {"cryptbase.dll", "cryptsp.dll", "sechost.dll", "netutils.dll", "srvcli.dll", "wkscli.dll", "samcli.dll", "logoncli.dll",
		"dsrole.dll", "browcli.dll", "schedcli.dll", "mssip32.dll", "softpub.dll", "olepro32.dll", "schannel.dll", "msdmo.dll", "rtutils.dll", "snmpapi.dll",
		"wlanapi.dll", "qwave.dll", "virtdisk.dll", "dhcpcsvc6.dll", "newdev.dll", "fltlib.dll", "avifil32.dll", "mfplay.dll",
		"clusapi.dll", "wimgapi.dll", "mprapi.dll", "davclnt.dll", "fwpuclnt.dll", "rasdlg.dll", "amsi.dll", "wldp.dll", "wofutil.dll", "winbrand.dll",
		"magnification.dll", "cryptnet.dll", "cards.dll", "ctl3d32.dll", "faultrep.dll", "xolehlp.dll", "twain_32.dll", "twaindsm.dll", "initpki.dll",
		"cryptdll.dll", "mscat32.dll"};
	int missing = 0;
	for (int index = 0; index < (int)ARRAYSIZE(libraries); ++index) {
		const HMODULE library = LoadLibraryA(libraries[index]);
		const BYTE *const base = (const BYTE *)library;
		const IMAGE_NT_HEADERS *header;
		const IMAGE_EXPORT_DIRECTORY *exports;
		if (!library) {
			tell("no library", libraries[index]);
			++missing;
			continue;
		}
		header = (const IMAGE_NT_HEADERS *)(base + ((const IMAGE_DOS_HEADER *)base)->e_lfanew);
		exports = (const IMAGE_EXPORT_DIRECTORY *)(base + header->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress);
		CHECK((const BYTE *)exports != base && exports->NumberOfNames);
		for (DWORD each = 0; each < exports->NumberOfNames; ++each) {
			const char *const name = (const char *)base + ((const DWORD *)(base + exports->AddressOfNames))[each];
			if (!GetProcAddress(library, name)) {
				tell(libraries[index], name);
				++missing;
			}
		}
	}
	CHECK(!missing);
	return 0;
}

static int check_wireless(void)
{
	const HMODULE library = LoadLibraryW(L"wlanapi.dll");
	FUNCTION(DWORD, WlanOpenHandle, DWORD, PVOID, PDWORD, PHANDLE);
	FUNCTION(DWORD, WlanCloseHandle, HANDLE, PVOID);
	FUNCTION(DWORD, WlanEnumInterfaces, HANDLE, PVOID, DWORD **);
	FUNCTION(VOID, WlanFreeMemory, PVOID);
	HANDLE handle = NULL;
	DWORD version = 0, *list = NULL;
	CHECK(WlanOpenHandle(2, NULL, &version, NULL) == ERROR_INVALID_PARAMETER);
	CHECK(WlanOpenHandle(2, NULL, &version, &handle) == ERROR_SUCCESS && version == 2 && handle);
	CHECK(WlanEnumInterfaces(NULL, NULL, &list) != ERROR_SUCCESS);
	CHECK(WlanEnumInterfaces(handle, NULL, &list) == ERROR_SUCCESS && list && !list[0]);
	WlanFreeMemory(list);
	CHECK(WlanCloseHandle(handle, NULL) == ERROR_SUCCESS);
	return 0;
}

static int check_disks(void)
{
	HMODULE library = LoadLibraryW(L"virtdisk.dll");
	FUNCTION(DWORD, GetStorageDependencyInformation, HANDLE, int, ULONG, DWORD *, PULONG);
	FUNCTION(DWORD, GetAllAttachedVirtualDiskPhysicalPaths, PULONG, PWSTR);
	DWORD answer[2] = {1, 7};
	ULONG used = 0, size = 64;
	WCHAR paths[32] = L"x";
	HANDLE found = NULL;
	CHECK(GetStorageDependencyInformation(NULL, 0, sizeof answer, answer, &used) == ERROR_SUCCESS && !answer[1] && used == sizeof answer);
	CHECK(GetAllAttachedVirtualDiskPhysicalPaths(&size, paths) == ERROR_SUCCESS && !*paths);
	library = LoadLibraryW(L"fltlib.dll");
	FUNCTION(HRESULT, FilterFindFirst, int, LPVOID, DWORD, LPDWORD, LPHANDLE);
	CHECK(FilterFindFirst(0, paths, sizeof paths, &size, &found) == HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS));
	return 0;
}

static int check_quality(void)
{
	const HMODULE library = LoadLibraryW(L"qwave.dll");
	FUNCTION(BOOL, QOSCreateHandle, WORD *, PHANDLE);
	FUNCTION(BOOL, QOSCloseHandle, HANDLE);
	FUNCTION(BOOL, QOSAddSocketToFlow, HANDLE, SOCKET, void *, int, DWORD, ULONG *);
	FUNCTION(BOOL, QOSRemoveSocketFromFlow, HANDLE, SOCKET, ULONG, DWORD);
	WORD version[2] = {1, 0}, other[2] = {9, 0};
	struct sockaddr_in to = {AF_INET};
	WSADATA data;
	HANDLE handle = NULL;
	ULONG flow = 0;
	SOCKET udp;
	CHECK(!QOSCreateHandle(other, &handle) && GetLastError() == ERROR_INVALID_PARAMETER);
	CHECK(QOSCreateHandle(version, &handle) && handle);
	CHECK(!WSAStartup(MAKEWORD(2, 2), &data) && (udp = socket(AF_INET, SOCK_DGRAM, 0)) != INVALID_SOCKET);
	to.sin_port = htons(9);
	to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	CHECK(!QOSAddSocketToFlow(handle, INVALID_SOCKET, &to, 3, 2, &flow));
	CHECK(QOSAddSocketToFlow(handle, udp, &to, 3, 2, &flow) && flow);
	CHECK(QOSRemoveSocketFromFlow(handle, udp, flow, 0));
	CHECK(QOSCloseHandle(handle) && !closesocket(udp));
	return 0;
}

static int check_identifiers(void)
{
	/* The pointer follows the number without a gap in 64-bit programs too. */
#pragma pack(push, 4)
	typedef struct {
		UINT length;
		UINT *ids;
	} identifier;
#pragma pack(pop)
	const HMODULE library = LoadLibraryW(L"snmpapi.dll");
	FUNCTION(int, SnmpUtilOidCpy, identifier *, identifier *);
	FUNCTION(int, SnmpUtilOidAppend, identifier *, identifier *);
	FUNCTION(int, SnmpUtilOidCmp, identifier *, identifier *);
	FUNCTION(void, SnmpUtilOidFree, identifier *);
	FUNCTION(LPSTR, SnmpUtilOidToA, identifier *);
	UINT numbers[] = {1, 3, 6, 1}, more[] = {2, 1};
	identifier root = {4, numbers}, tail = {2, more}, made = {0, NULL};
	CHECK(SnmpUtilOidCpy(&made, &root) && made.length == 4 && made.ids != numbers && !SnmpUtilOidCmp(&made, &root));
	CHECK(SnmpUtilOidAppend(&made, &tail) && made.length == 6 && SnmpUtilOidCmp(&made, &root) > 0);
	CHECK(!lstrcmpA(SnmpUtilOidToA(&made), "1.3.6.1.2.1"));
	SnmpUtilOidFree(&made);
	CHECK(!made.ids);
	return 0;
}

static int check_transforms(void)
{
	static const CLSID own = {0x7a6e6c11, 0x3f2b, 0x4d1a, {0x91, 0x20, 0x5a, 0x1e, 0x77, 0x40, 0x11, 0x01}};
	static const GUID category = {0x57f2db8b, 0xe6bb, 0x4513, {0x9d, 0x43, 0xdc, 0xd2, 0xa6, 0x59, 0x31, 0x25}};
	static const GUID audio = {0x73647561, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}};
	const HMODULE library = LoadLibraryW(L"msdmo.dll");
	FUNCTION(HRESULT, DMORegister, LPCWSTR, REFCLSID, REFGUID, DWORD, DWORD, const void *, DWORD, const void *);
	FUNCTION(HRESULT, DMOUnregister, REFCLSID, REFGUID);
	FUNCTION(HRESULT, DMOGetName, REFCLSID, WCHAR *);
	FUNCTION(HRESULT, DMOEnum, REFGUID, DWORD, DWORD, const void *, DWORD, const void *, IEnumDMO **);
	FUNCTION(HRESULT, MoInitMediaType, DMO_MEDIA_TYPE *, DWORD);
	FUNCTION(HRESULT, MoFreeMediaType, DMO_MEDIA_TYPE *);
	const GUID type[2] = {audio, audio};
	DMO_MEDIA_TYPE media;
	IEnumDMO *list;
	CLSID found;
	WCHAR name[80], *said = NULL;
	DWORD got = 0;
	BOOL seen = FALSE;
	CHECK(SUCCEEDED(CoInitialize(NULL)));
	CHECK(MoInitMediaType(&media, 32) == S_OK && media.pbFormat && media.cbFormat == 32 && MoFreeMediaType(&media) == S_OK);
	CHECK(DMORegister(L"A transform", &own, &category, 0, 1, type, 1, type) == S_OK);
	CHECK(DMOGetName(&own, name) == S_OK && !lstrcmpW(name, L"A transform"));
	CHECK(DMOEnum(&category, 0, 1, type, 0, NULL, &list) == S_OK);
	while (list->lpVtbl->Next(list, 1, &found, &said, &got) == S_OK && got == 1) {
		seen |= IsEqualGUID(&found, &own) && said && !lstrcmpW(said, L"A transform");
		CoTaskMemFree(said);
	}
	list->lpVtbl->Release(list);
	CHECK(seen);
	CHECK(SUCCEEDED(DMOUnregister(&own, &category)) && DMOGetName(&own, name) != S_OK);
	CoUninitialize();
	return 0;
}

static int check_policies(void)
{
	HMODULE library = LoadLibraryW(L"amsi.dll");
	FUNCTION(HRESULT, AmsiInitialize, LPCWSTR, void **);
	FUNCTION(HRESULT, AmsiScanString, void *, LPCWSTR, LPCWSTR, void *, int *);
	FUNCTION(void, AmsiUninitialize, void *);
	void *context = NULL;
	int result = 0;
	DWORD state = 7;
	BOOL found = TRUE;
	WCHAR path[MAX_PATH], *text;
	struct {
		UINT32 size;
		WCHAR *name;
	} *blob = NULL;
	CHECK(AmsiInitialize(L"raven", &context) == S_OK && AmsiScanString(context, L"script", L"name", NULL, &result) == S_OK && result == 1);
	AmsiUninitialize(context);
	library = LoadLibraryW(L"wldp.dll");
	FUNCTION(HRESULT, WldpGetLockdownPolicy, void *, DWORD *, DWORD);
	CHECK(WldpGetLockdownPolicy(NULL, &state, 0) == S_OK && !state);
	library = LoadLibraryW(L"wofutil.dll");
	FUNCTION(HRESULT, WofIsExternalFile, LPCWSTR, BOOL *, ULONG *, void *, ULONG *);
	CHECK(GetModuleFileNameW(NULL, path, MAX_PATH) && WofIsExternalFile(path, &found, NULL, NULL, NULL) == S_OK && !found);
	library = LoadLibraryW(L"winbrand.dll");
	FUNCTION(WCHAR *, BrandingFormatString, LPCWSTR);
	CHECK((text = BrandingFormatString(L"%WINDOWS_SHORT%, 100% %x%")) && !lstrcmpW(text, L"Windows, 100% %x%") && !GlobalFree(text));
	library = LoadLibraryW(L"clusapi.dll");
	FUNCTION(DWORD, GetNodeClusterState, LPCWSTR, DWORD *);
	FUNCTION(void *, OpenCluster, LPCWSTR);
	CHECK(!GetNodeClusterState(NULL, &state) && !state && !OpenCluster(NULL) && GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST);
	library = LoadLibraryW(L"fwpuclnt.dll");
	FUNCTION(DWORD, FwpmGetAppIdFromFileName0, LPCWSTR, void *);
	FUNCTION(void, FwpmFreeMemory0, void *);
	FUNCTION(DWORD, FwpmEngineOpen0, LPCWSTR, UINT32, void *, void *, void **);
	CHECK(!FwpmGetAppIdFromFileName0(L"C:\\Windows\\System32\\Winbrand.dll", &blob) && blob && blob->size == (lstrlenW(blob->name) + 1) * sizeof(WCHAR));
	CHECK(blob->name[0] == L'\\' && !lstrcmpW(blob->name + lstrlenW(blob->name) - 13, L"\\winbrand.dll"));
	FwpmFreeMemory0(&blob);
	CHECK(!blob && FwpmEngineOpen0(NULL, 10, NULL, NULL, &context) == EPT_S_NOT_REGISTERED);
	return 0;
}

static int check_magnifier(void)
{
	const HMODULE library = LoadLibraryW(L"magnification.dll");
	FUNCTION(BOOL, MagInitialize, void);
	FUNCTION(BOOL, MagUninitialize, void);
	FUNCTION(BOOL, MagSetWindowSource, HWND, RECT);
	FUNCTION(BOOL, MagGetWindowSource, HWND, RECT *);
	FUNCTION(BOOL, MagSetWindowTransform, HWND, const void *);
	FUNCTION(BOOL, MagGetFullscreenTransform, float *, int *, int *);
	const float twice[3][3] = {{2, 0, 0}, {0, 2, 0}, {0, 0, 1}};
	RECT source = {10, 20, 30, 40}, got = {0};
	float level = 0;
	int x = 1, y = 1;
	HWND window;
	CHECK(MagInitialize() && (window = CreateWindowExW(0, L"Magnifier", NULL, WS_POPUP, 0, 0, 40, 40, NULL, NULL, NULL, NULL)));
	CHECK(MagSetWindowTransform(window, twice) && MagSetWindowSource(window, source) && MagGetWindowSource(window, &got));
	CHECK(got.left == 10 && got.bottom == 40 && !MagGetWindowSource(GetDesktopWindow(), &got));
	SendMessageW(window, WM_PAINT, 0, 0);
	CHECK(MagGetFullscreenTransform(&level, &x, &y) && level == 1 && !x && !y);
	CHECK(DestroyWindow(window) && MagUninitialize());
	return 0;
}

static int check_retrieval(void)
{
	const HMODULE library = LoadLibraryW(L"cryptnet.dll");
	FUNCTION(BOOL, CryptRetrieveObjectByUrlW, LPCWSTR, LPCSTR, DWORD, DWORD, void **, void *, void *, void *, void *);
	struct {
		DWORD count;
		struct {
			DWORD size;
			BYTE *bytes;
		} *items;
	} *objects = NULL;
	WCHAR path[MAX_PATH], address[MAX_PATH + 16];
	HANDLE file;
	DWORD done;
	GetTempPathW(MAX_PATH - 32, path);
	wsprintfW(address, L"%sraven-%x.bin", path, GetCurrentProcessId());
	lstrcpyW(path, address);
	file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	CHECK(file != INVALID_HANDLE_VALUE && WriteFile(file, "list", 4, &done, NULL) && CloseHandle(file));
	wsprintfW(address, L"file:///%s", path);
	CHECK(CryptRetrieveObjectByUrlW(address, NULL, 0, 0, (void **)&objects, NULL, NULL, NULL, NULL));
	CHECK(objects->count == 1 && objects->items->size == 4 && objects->items->bytes[0] == 'l');
	CHECK(!CryptRetrieveObjectByUrlW(address, (LPCSTR)1, 0, 0, (void **)&objects, NULL, NULL, NULL, NULL));
	DeleteFileW(path);
	CHECK(!CryptRetrieveObjectByUrlW(address, NULL, 0, 0, (void **)&objects, NULL, NULL, NULL, NULL) && GetLastError() == ERROR_FILE_NOT_FOUND);
	return 0;
}

/* The sessions of the machine, and the name of the user in the one of the program. */
static int check_sessions(void)
{
	const HMODULE library = LoadLibraryW(L"wtsapi32.dll");
	struct Session {
		DWORD id;
		WCHAR *station;
		int state;
	} *sessions = NULL;
	FUNCTION(BOOL, WTSEnumerateSessionsW, HANDLE, DWORD, DWORD, void *, DWORD *);
	FUNCTION(BOOL, WTSQuerySessionInformationW, HANDLE, DWORD, int, WCHAR **, DWORD *);
	FUNCTION(BOOL, WTSQuerySessionInformationA, HANDLE, DWORD, int, char **, DWORD *);
	FUNCTION(void, WTSFreeMemory, void *);
	const int user_name = 5, active = 0;
	DWORD count = 0, size = 0, own = 0, room = 64;
	WCHAR *name = NULL, user[64];
	char *narrow = NULL;
	BOOL found = FALSE;
	CHECK(ProcessIdToSessionId(GetCurrentProcessId(), &own));
	CHECK(WTSEnumerateSessionsW(NULL, 0, 1, &sessions, &count) && count >= 1);
	for (DWORD index = 0; index < count; ++index)
		found |= sessions[index].id == own && sessions[index].state == active && sessions[index].station[0];
	CHECK(found);
	WTSFreeMemory(sessions);
	CHECK(GetUserNameW(user, &room) && WTSQuerySessionInformationW(NULL, (DWORD)-1, user_name, &name, &size));
	CHECK(!lstrcmpiW(name, user) && size == (lstrlenW(user) + 1) * sizeof *user);
	CHECK(WTSQuerySessionInformationA(NULL, (DWORD)-1, user_name, &narrow, &size) && size == (DWORD)lstrlenA(narrow) + 1 && lstrlenA(narrow) == lstrlenW(name));
	WTSFreeMemory(name);
	WTSFreeMemory(narrow);
	return 0;
}

/* The one plan of the machine with its settings, and the plans of the older calls. */
static int check_power(void)
{
	const HMODULE library = LoadLibraryW(L"powrprof.dll");
	static const GUID processor = {0x54533251, 0x82be, 0x4824, {0x96, 0xc1, 0x47, 0xb6, 0x0b, 0x74, 0x0d, 0x00}};
	static const GUID most = {0xbc5038f7, 0x23e0, 0x4960, {0x96, 0xda, 0x33, 0xab, 0xaf, 0x59, 0x35, 0xec}};
	FUNCTION(DWORD, PowerGetActiveScheme, HKEY, GUID **);
	FUNCTION(DWORD, PowerReadACValueIndex, HKEY, const GUID *, const GUID *, const GUID *, DWORD *);
	FUNCTION(DWORD, PowerReadACValue, HKEY, const GUID *, const GUID *, const GUID *, DWORD *, BYTE *, DWORD *);
	FUNCTION(DWORD, PowerEnumerate, HKEY, const GUID *, const GUID *, int, ULONG, UCHAR *, DWORD *);
	FUNCTION(BOOLEAN, GetActivePwrScheme, UINT *);
	FUNCTION(BOOLEAN, SetActivePwrScheme, UINT, void *, void *);
	FUNCTION(BOOLEAN, DeletePwrScheme, UINT);
	const int schemes = 16;
	GUID *plan = NULL, listed;
	DWORD value = 0, type = 0, size = 1;
	UINT was = 0, now = 0;
	CHECK(!PowerGetActiveScheme(NULL, &plan) && !PowerReadACValueIndex(NULL, plan, &processor, &most, &value) && value == 100);
	CHECK(PowerReadACValue(NULL, plan, &processor, &most, &type, (BYTE *)&value, &size) == ERROR_MORE_DATA && size == 4 && type == REG_DWORD);
	size = sizeof listed;
	CHECK(!PowerEnumerate(NULL, NULL, NULL, schemes, 0, (UCHAR *)&listed, &size) && IsEqualGUID(&listed, plan));
	CHECK(PowerEnumerate(NULL, NULL, NULL, schemes, 1, (UCHAR *)&listed, &size) == ERROR_NO_MORE_ITEMS);
	LocalFree(plan);
	CHECK(GetActivePwrScheme(&was) && SetActivePwrScheme(3, NULL, NULL) && GetActivePwrScheme(&now) && now == 3);
	CHECK(!DeletePwrScheme(3) && !SetActivePwrScheme(4000, NULL, NULL) && SetActivePwrScheme(was, NULL, NULL));
	return 0;
}

/* The hashes of a password as the published examples have them. */
static int check_hashes(void)
{
	const HMODULE library = LoadLibraryW(L"advapi32.dll");
	struct Counted {
		DWORD length, room;
		BYTE *bytes;
	};
	FUNCTION(LONG, SystemFunction004, const struct Counted *, const struct Counted *, struct Counted *);
	FUNCTION(LONG, SystemFunction005, const struct Counted *, const struct Counted *, struct Counted *);
	FUNCTION(LONG, SystemFunction006, const char *, BYTE *);
	FUNCTION(LONG, SystemFunction032, struct Counted *, const struct Counted *);
	static const BYTE expected[16] = {0xe5, 0x2c, 0xac, 0x67, 0x41, 0x9a, 0x9a, 0x22, 0x4a, 0x3b, 0x10, 0x8f, 0x3f, 0xa6, 0xcb, 0x6d};
	static const BYTE stream[9] = {0xbb, 0xf3, 0x16, 0xe8, 0xd9, 0x40, 0xaf, 0x0a, 0xd3};
	BYTE hash[16], sealed[24], opened[16], text[] = "Plaintext";
	const struct Counted key = {3, 3, (BYTE *)"Key"}, in = {9, 9, text};
	struct Counted out = {0, sizeof sealed, sealed}, back = {0, sizeof opened, opened}, data = {9, 9, text};
	CHECK(!SystemFunction006("PASSWORD", hash));
	for (int at = 0; at < 16; ++at)
		CHECK(hash[at] == expected[at]);
	CHECK(!SystemFunction004(&in, &key, &out) && out.length == 24 && !SystemFunction005(&out, &key, &back) && back.length == 9);
	for (int at = 0; at < 9; ++at)
		CHECK(opened[at] == text[at]);
	CHECK(!SystemFunction032(&data, &key));
	for (int at = 0; at < 9; ++at)
		CHECK(text[at] == stream[at]);
	return 0;
}

/* The colours of a card: its paper, its signs, and what shows through where there is none. */
static int check_cards(void)
{
	const HMODULE library = LoadLibraryW(L"cards.dll");
	FUNCTION(BOOL, cdtInit, int *, int *);
	FUNCTION(BOOL, cdtDraw, HDC, int, int, int, int, DWORD);
	FUNCTION(BOOL, cdtDrawExt, HDC, int, int, int, int, int, int, DWORD);
	FUNCTION(void, cdtTerm, void);
	const HDC dc = CreateCompatibleDC(NULL);
	const BITMAPINFO info = {{sizeof info.bmiHeader, 160, -200, 1, 32, BI_RGB}};
	const RECT whole = {0, 0, 160, 200};
	void *bits;
	int width = 0, height = 0;
	CHECK(cdtInit(&width, &height) && width == 71 && height == 96);
	SelectObject(dc, CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0));
	FillRect(dc, &whole, GetStockObject(GRAY_BRUSH));
	/* The ace of diamonds, then of spades: one large sign in the middle. */
	CHECK(cdtDraw(dc, 0, 0, 1, 0, 0) && GetPixel(dc, 35, 48) == RGB(200, 0, 0) && GetPixel(dc, 35, 10) == RGB(255, 255, 255) && GetPixel(dc, 0, 48) == 0);
	CHECK(cdtDraw(dc, 0, 0, 3, 0, 0) && GetPixel(dc, 35, 46) == 0 && cdtDraw(dc, 0, 0, 3, 2, 0) && GetPixel(dc, 35, 46) == RGB(255, 255, 255));
	/* An empty place, and none at all. */
	CHECK(cdtDraw(dc, 0, 0, 0, 3, RGB(0, 128, 0)) && GetPixel(dc, 35, 48) == RGB(0, 128, 0) && GetPixel(dc, 0, 48) == 0);
	CHECK(cdtDraw(dc, 0, 0, 0, 4, RGB(0, 128, 0)) && GetPixel(dc, 0, 48) == RGB(0, 128, 0) && GetPixel(dc, 100, 100) == RGB(128, 128, 128));
	CHECK(cdtDrawExt(dc, 0, 0, 142, 192, 5, 0, 0) && GetPixel(dc, 71, 30) != RGB(0, 128, 0) && !cdtDraw(dc, 0, 0, 52, 0, 0) && cdtDraw(dc, 0, 0, 54, 1, 0));
	cdtTerm();
	DeleteDC(dc);
	return 0;
}

/* The manager of scanners, which has none. */
static int check_scanners(void)
{
	const HMODULE library = LoadLibraryW(L"twain_32.dll");
	FUNCTION(WORD, DSM_Entry, void *, void *, DWORD, WORD, WORD, void *);
	BYTE program[156] = {0}, scanner[156];
	WORD status[2];
	HWND window = NULL;
	CHECK(DSM_Entry && GetProcAddress(library, (const char *)1) == (FARPROC)DSM_Entry);
	CHECK(DSM_Entry(program, NULL, 1, 3, 4, scanner) == 1 && !DSM_Entry(program, NULL, 1, 8, 1, status) && status[0] == 11);
	CHECK(!DSM_Entry(program, NULL, 1, 4, 0x301, &window) && program[0]);
	CHECK(DSM_Entry(program, NULL, 1, 3, 4, scanner) == 7 && !DSM_Entry(program, NULL, 1, 8, 1, status) && status[0] == 3);
	CHECK(!DSM_Entry(program, NULL, 1, 4, 0x302, &window));
	return 0;
}

static int check_digest(void)
{
	static const BYTE expected[16] = {0x90, 0x01, 0x50, 0x98, 0x3c, 0xd2, 0x4f, 0xb0, 0xd6, 0x96, 0x3f, 0x7d, 0x28, 0xe1, 0x7f, 0x72};
	const HMODULE library = LoadLibraryW(L"cryptdll.dll");
	struct Digest {
		DWORD counts[2], state[4];
		BYTE in[64], digest[16];
	} digest;
	FUNCTION(void, MD5Init, struct Digest *);
	FUNCTION(void, MD5Update, struct Digest *, const void *, UINT);
	FUNCTION(void, MD5Final, struct Digest *);
	MD5Init(&digest);
	MD5Update(&digest, "abc", 3);
	MD5Final(&digest);
	for (int at = 0; at < 16; ++at)
		CHECK(digest.digest[at] == expected[at]);
	return 0;
}

int raven_entry(void)
{
	int failed;
	if ((failed = check_names()) || (failed = check_wireless()) || (failed = check_disks()) || (failed = check_quality()) || (failed = check_identifiers()) ||
		(failed = check_transforms()) || (failed = check_policies()) || (failed = check_magnifier()) || (failed = check_retrieval()) ||
		(failed = check_sessions()) || (failed = check_power()) || (failed = check_hashes()) ||
		(failed = check_cards()) || (failed = check_scanners()) || (failed = check_digest()))
		return failed;
	return 0;
}
