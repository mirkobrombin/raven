#include <windows.h>

// A program that imports nothing from ntdll.dll and loads a library that does once it runs: the library finds there what clr.dll
// asks for when mscoree.dll loads it. The exit code names the first step that failed.
int raven_entry(void)
{
	const HMODULE library = LoadLibraryW(L"late-ntdll.dll");
	if (!library)
		return 1;
	int (*value)(void) = (int (*)(void))GetProcAddress(library, "late_ntdll_value");
	if (!value)
		return 2;
	const int result = value();
	return result == 42 ? 0 : 10 + result;
}
