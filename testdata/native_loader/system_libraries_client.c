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
		"magnification.dll", "cryptnet.dll"};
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
	typedef struct {
		UINT length;
		UINT *ids;
	} identifier;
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
