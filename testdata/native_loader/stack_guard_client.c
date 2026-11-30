#include <windows.h>

// The guard pages Java's runtime puts at the low end of each thread's stack: it finds the stack's reservation, commits the
// lowest pages and protects them as guard pages, then lifts the guard. Returns 0, or the number of the check that failed.
static volatile LONG guard_hits;
static volatile ULONG_PTR guard_address;

// Counts the guard page violation and runs the write again, which now reaches the page.
static LONG CALLBACK note_guard(EXCEPTION_POINTERS *exception)
{
	if (exception->ExceptionRecord->ExceptionCode != STATUS_GUARD_PAGE_VIOLATION)
		return EXCEPTION_CONTINUE_SEARCH;
	++guard_hits;
	guard_address = exception->ExceptionRecord->ExceptionInformation[1];
	return EXCEPTION_CONTINUE_EXECUTION;
}

static DWORD WINAPI guard_stack(void *unused)
{
	MEMORY_BASIC_INFORMATION here;
	if (!VirtualQuery(&here, &here, sizeof(here)) || here.State != MEM_COMMIT)
		return 1;
	char *const low = (char *)here.AllocationBase;
	MEMORY_BASIC_INFORMATION bottom;
	if (!VirtualQuery(low, &bottom, sizeof(bottom)) || bottom.AllocationBase != here.AllocationBase || bottom.State != MEM_RESERVE)
		return 2;
	const SIZE_T size = 4 * 4096;
	if (VirtualAlloc(low, size, MEM_COMMIT, PAGE_READWRITE) != low)
		return 3;
	DWORD previous = 0;
	if (!VirtualProtect(low, size, PAGE_READWRITE | PAGE_GUARD, &previous) || previous != PAGE_READWRITE)
		return 4;
	if (!VirtualQuery(low, &bottom, sizeof(bottom)) || bottom.Protect != (PAGE_READWRITE | PAGE_GUARD) || bottom.RegionSize < size)
		return 5;
	if (!VirtualProtect(low, size, PAGE_READWRITE, &previous) || previous != (PAGE_READWRITE | PAGE_GUARD))
		return 6;
	// The first touch of a guarded page is a guard page violation at that address; the guard is then gone from that page only.
	if (!VirtualProtect(low, size, PAGE_READWRITE | PAGE_GUARD, &previous) || !AddVectoredExceptionHandler(1, note_guard))
		return 7;
	volatile char *const touched = low + 4096;
	*touched = 1;
	if (guard_hits != 1 || guard_address != (ULONG_PTR)touched)
		return 8;
	*touched = 2;
	if (guard_hits != 1 || *touched != 2)
		return 9;
	if (!VirtualQuery(low, &bottom, sizeof(bottom)) || bottom.Protect != (PAGE_READWRITE | PAGE_GUARD) || bottom.RegionSize != 4096)
		return 10;
	if (!VirtualQuery(low + 4096, &bottom, sizeof(bottom)) || bottom.Protect != PAGE_READWRITE || bottom.RegionSize != 4096)
		return 11;
	// Windows refuses a guard over no access.
	if (VirtualProtect(low, size, PAGE_NOACCESS | PAGE_GUARD, &previous))
		return 12;
	return 0;
}

int raven_entry(void)
{
	HANDLE thread = CreateThread(NULL, 1024 * 1024, guard_stack, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
	DWORD code = 99;
	if (!thread || WaitForSingleObject(thread, 10000) != WAIT_OBJECT_0 || !GetExitCodeThread(thread, &code))
		return 90;
	CloseHandle(thread);
	return (int)code;
}
