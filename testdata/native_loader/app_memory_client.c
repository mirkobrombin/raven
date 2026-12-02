#define WIN32_LEAN_AND_MEAN
#include <windows.h>

// The memory functions an app of the Windows Runtime calls (memoryapi.h), and the gaming device it runs on, through the contracts it imports
// them from. VirtualAllocFromApp commits no executable page, and VirtualProtectFromApp never makes a page writable and executable at once;
// a PC is no Xbox. The exit code names the first check that failed.

int raven_entry(void)
{
	HMODULE memory = LoadLibraryW(L"api-ms-win-core-memory-l1-1-3.dll"), gaming = LoadLibraryW(L"api-ms-win-gaming-deviceinformation-l1-1-0.dll");
	void *(WINAPI *allocate)(void *, SIZE_T, ULONG, ULONG) = memory ? (void *)GetProcAddress(memory, "VirtualAllocFromApp") : NULL;
	BOOL (WINAPI *protect)(void *, SIZE_T, ULONG, ULONG *) = memory ? (void *)GetProcAddress(memory, "VirtualProtectFromApp") : NULL;
	HRESULT (WINAPI *device)(UINT32 *) = gaming ? (void *)GetProcAddress(gaming, "GetGamingDeviceModelInformation") : NULL;
	if (!allocate || !protect || !device)
		return 1;
	unsigned char *page = allocate(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
	if (!page)
		return 2;
	page[0] = 0xc3;
	if (allocate(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE) || allocate(NULL, 4096, MEM_COMMIT, PAGE_EXECUTE_READ))
		return 3;
	ULONG old = 0;
	if (protect(page, 4096, PAGE_EXECUTE_READWRITE, &old) || protect(page, 4096, PAGE_EXECUTE_WRITECOPY, &old))
		return 4;
	if (!protect(page, 4096, PAGE_EXECUTE_READ, &old) || old != PAGE_READWRITE || ((int (*)(void))page)(), 0)
		return 5;
	if (!VirtualFree(page, 0, MEM_RELEASE))
		return 6;
	UINT32 model[2] = {0xffffffff, 0xffffffff};
	return device(model) == S_OK && !model[0] && !model[1] ? 0 : 7;
}
