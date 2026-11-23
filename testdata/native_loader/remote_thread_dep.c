#include <windows.h>

// A library the program imports: its DllMain has run once the process is initialised.
static int attached;

BOOL WINAPI DllMainCRTStartup(HINSTANCE instance, DWORD reason, void *reserved)
{
	(void)instance, (void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		attached = 1;
	return TRUE;
}

__declspec(dllexport) int dep_attached(void) { return attached; }
__declspec(dllexport) int dep_value(void) { return 1; }
