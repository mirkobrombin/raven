#include <windows.h>

// A library loaded after the program has redirected one of its imports.
BOOL WINAPI DllMainCRTStartup(HINSTANCE instance, DWORD reason, void *reserved)
{
	(void)instance, (void)reason, (void)reserved;
	return TRUE;
}

__declspec(dllexport) int library_value(void) { return 5; }
