/* A stand-in for Steam's own Windows steamclient64.dll, for the test of the bridge: an export of the same name as the bridge's, an import from
 * a Steam library no prefix has, and an entry point that refuses to start. The runtime must map it alone and send CreateInterface to the bridge.
 * Each function starts 16 bytes from the next (-falign-functions=16), room for the 12-byte jump the bridge writes over it. */
#include <windows.h>

__declspec(dllimport) double Plat_FloatTime(void);

__declspec(dllexport) void *CreateInterface(const char *version, int *code)
{
	return Plat_FloatTime() > 0 ? NULL : NULL;
}

__declspec(dllexport) BOOLEAN Steam_BGetCallback(int pipe, void *message, int *unused) { return FALSE; }
__declspec(dllexport) BOOLEAN Steam_FreeLastCallback(int pipe) { return FALSE; }
__declspec(dllexport) BOOLEAN Steam_GetAPICallResult(int pipe, UINT64 call, void *data, int size, int id, BOOLEAN *failed) { return FALSE; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	return FALSE;
}
