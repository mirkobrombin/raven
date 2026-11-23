/* A program's own steamclient64.dll (an emulator's, a server's), for the test of the bridge: the bridge leaves its exports as they are.
 * Its function has room for the bridge's 12-byte jump (-falign-functions=16), so only the bridge's choice of module keeps it out. */
#include <windows.h>

__declspec(dllexport) void *CreateInterface(const char *version, int *code)
{
	return NULL;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	return TRUE;
}
