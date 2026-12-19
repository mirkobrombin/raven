// A 64-bit program based at 0x400000, as the C# compilers base theirs: the address is free in a new process, so the program loads there
// whichever bootstrap the runtime started it with. The exit code names the first check that failed.
#include <windows.h>

int raven_entry(void)
{
	if (GetModuleHandleW(NULL) != (HMODULE)0x400000)
		return 1;
	return 0;
}
