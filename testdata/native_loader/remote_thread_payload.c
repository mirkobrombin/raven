#include <windows.h>

// The library a loader injects, as the SKSE loader does: its first export runs in the remote thread, after LoadLibraryA and before the
// program's main thread, and redirects one of the program's imports.
BOOL WINAPI DllMainCRTStartup(HINSTANCE instance, DWORD reason, void *reserved)
{
	(void)instance, (void)reason, (void)reserved;
	return TRUE;
}

static int hooked(void) { return 42; }

__declspec(dllexport) DWORD start(void)
{
	// The first thread to run initialised the process: the program's imports are bound and their libraries attached.
	HMODULE dep = GetModuleHandleA("remote-thread-dep.dll");
	int (*attached)(void) = dep ? (int (*)(void))GetProcAddress(dep, "dep_attached") : NULL;
	if (!attached || !attached())
		return 2;
	FARPROC target = GetProcAddress(dep, "dep_value");
	BYTE *base = (BYTE *)GetModuleHandleA(NULL);
	IMAGE_NT_HEADERS *headers = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
	IMAGE_IMPORT_DESCRIPTOR *import = (IMAGE_IMPORT_DESCRIPTOR *)(base +
		headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
	for (; import->Name; ++import)
		for (IMAGE_THUNK_DATA *slot = (IMAGE_THUNK_DATA *)(base + import->FirstThunk); slot->u1.Function; ++slot)
			if (slot->u1.Function == (ULONG_PTR)target) {
				DWORD old;
				if (!VirtualProtect(&slot->u1.Function, sizeof slot->u1.Function, PAGE_READWRITE, &old))
					return 4;
				slot->u1.Function = (ULONG_PTR)hooked;
				VirtualProtect(&slot->u1.Function, sizeof slot->u1.Function, old, &old);
				return 0x5e5e;
			}
	return 3;
}
