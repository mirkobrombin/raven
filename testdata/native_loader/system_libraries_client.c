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
