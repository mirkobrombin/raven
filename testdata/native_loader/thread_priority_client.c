#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static DWORD WINAPI rest(LPVOID event)
{
	WaitForSingleObject((HANDLE)event, INFINITE);
	return 0;
}

/* A priority is set and read through the current thread's pseudo handle as through a real handle, as CoreMessaging raises its own
   thread's, and a handle that is no thread fails with ERROR_INVALID_HANDLE. */
int raven_entry(void)
{
	HANDLE self = GetCurrentThread();
	if (!SetThreadPriority(self, THREAD_PRIORITY_TIME_CRITICAL))
		return 1;
	if (GetThreadPriority(self) != THREAD_PRIORITY_TIME_CRITICAL)
		return 2;
	if (!SetThreadPriority(self, THREAD_PRIORITY_NORMAL) || GetThreadPriority(self) != THREAD_PRIORITY_NORMAL)
		return 3;
	HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL);
	HANDLE other = event ? CreateThread(NULL, 0, rest, event, 0, NULL) : NULL;
	if (!other)
		return 4;
	const BOOL lowered = SetThreadPriority(other, THREAD_PRIORITY_BELOW_NORMAL);
	const int priority = GetThreadPriority(other);
	SetEvent(event);
	WaitForSingleObject(other, INFINITE);
	CloseHandle(other);
	CloseHandle(event);
	if (!lowered || priority != THREAD_PRIORITY_BELOW_NORMAL)
		return 5;
	SetLastError(0);
	if (SetThreadPriority((HANDLE)(ULONG_PTR)0x1234, THREAD_PRIORITY_NORMAL) || GetLastError() != ERROR_INVALID_HANDLE)
		return 6;
	return 0;
}
