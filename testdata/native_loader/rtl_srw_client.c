// The ntdll forms of the slim reader/writer lock calls in a 32-bit program, which WinUI's composition imports from the RTL directly:
// they share the kernel32 forms' lock word. The exit code names the first check that failed.
#include <windows.h>

typedef VOID (WINAPI *lock_call)(PSRWLOCK);
typedef BOOLEAN (WINAPI *try_call)(PSRWLOCK);

int raven_entry(void)
{
	HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
	lock_call initialize = (lock_call)GetProcAddress(ntdll, "RtlInitializeSRWLock");
	lock_call acquire = (lock_call)GetProcAddress(ntdll, "RtlAcquireSRWLockExclusive");
	lock_call release = (lock_call)GetProcAddress(ntdll, "RtlReleaseSRWLockExclusive");
	try_call try_exclusive = (try_call)GetProcAddress(ntdll, "RtlTryAcquireSRWLockExclusive");
	lock_call acquire_shared = (lock_call)GetProcAddress(ntdll, "RtlAcquireSRWLockShared");
	lock_call release_shared = (lock_call)GetProcAddress(ntdll, "RtlReleaseSRWLockShared");
	try_call try_shared = (try_call)GetProcAddress(ntdll, "RtlTryAcquireSRWLockShared");
	lock_call initialize_variable = (lock_call)GetProcAddress(ntdll, "RtlInitializeConditionVariable");
	if (!initialize || !acquire || !release || !try_exclusive || !acquire_shared || !release_shared || !try_shared || !initialize_variable)
		return 1;
	SRWLOCK lock;
	lock.Ptr = (PVOID)7;
	initialize(&lock);
	if (lock.Ptr)
		return 2;
	acquire(&lock);
	if (try_exclusive(&lock) || try_shared(&lock))
		return 3;
	release(&lock);
	if (!try_exclusive(&lock))
		return 4;
	ReleaseSRWLockExclusive(&lock);
	acquire_shared(&lock);
	if (!try_shared(&lock) || try_exclusive(&lock))
		return 5;
	release_shared(&lock);
	ReleaseSRWLockShared(&lock);
	if (!TryAcquireSRWLockExclusive(&lock))
		return 6;
	release(&lock);
	// A lock is only its word: one that held memory leaves behind is free once the memory is cleared.
	acquire(&lock);
	if (!lock.Ptr)
		return 8;
	lock.Ptr = NULL;
	if (!try_exclusive(&lock))
		return 9;
	CONDITION_VARIABLE variable;
	variable.Ptr = (PVOID)7;
	initialize_variable((PSRWLOCK)&variable);
	return variable.Ptr ? 7 : 0;
}
