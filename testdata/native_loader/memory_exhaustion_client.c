// A process that gives up when memory runs out ends at once with STATUS_NO_MEMORY, as composition libraries do after a failed
// allocation. Returning at all is a failure.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

int raven_entry(void)
{
	void (WINAPI *give_up)(SIZE_T) = (void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "TerminateProcessOnMemoryExhaustion");
	if (!give_up)
		return 1;
	give_up(1 << 20);
	return 2;
}
