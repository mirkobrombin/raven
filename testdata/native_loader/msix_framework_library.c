#define WIN32_LEAN_AND_MEAN
#include <windows.h>

// A library of the framework package that the test app depends on: the app finds it through its package graph.

BOOL WINAPI DllMainCRTStartup(HINSTANCE instance, DWORD reason, void *reserved)
{
	return TRUE;
}

__declspec(dllexport) int WINAPI framework_answer(void)
{
	return 42;
}
