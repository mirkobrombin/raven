#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>

// A library of the framework package that the test app depends on: the app finds it through its package graph. It imports the C runtime,
// which is not in the package: a library loaded from the package graph still finds the system's.

BOOL WINAPI DllMainCRTStartup(HINSTANCE instance, DWORD reason, void *reserved)
{
	return TRUE;
}

__declspec(dllexport) int WINAPI framework_answer(void)
{
	return (int)strlen("forty-two!") * 4 + 2;
}
