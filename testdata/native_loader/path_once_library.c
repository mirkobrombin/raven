// A library beside the program that keeps one counter per image, so a second image of the same file would start from zero.
#include <windows.h>

static LONG count;

__declspec(dllexport) LONG path_once_next(void)
{
	return ++count;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	(void)instance;
	(void)reason;
	(void)reserved;
	return TRUE;
}
