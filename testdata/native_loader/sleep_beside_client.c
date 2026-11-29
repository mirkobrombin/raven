#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static volatile LONG asleep, apc_ran;

static DWORD WINAPI sleeper(void *parameter)
{
	(void)parameter;
	InterlockedExchange(&asleep, 1);
	Sleep(INFINITE);
	return 1;
}

static void CALLBACK note_apc(ULONG_PTR value)
{
	InterlockedExchange(&apc_ran, (LONG)value);
}

static DWORD WINAPI alertable(void *parameter)
{
	(void)parameter;
	InterlockedExchange(&asleep, 2);
	return SleepEx(INFINITE, TRUE);
}

/* Sleeps and yields a thread's host thread may answer beside the runtime: a sleep lasts its time, a thread asleep for good is suspended,
 * read and ended at once, and an alertable sleep still ends for the APC queued to it. */
int raven_entry(void)
{
	LARGE_INTEGER frequency, start, end;
	QueryPerformanceFrequency(&frequency);
	for (int round = 0; round < 1000; ++round) {
		SwitchToThread();
		Sleep(0);
		if (SleepEx(0, FALSE)) return 1;
	}
	QueryPerformanceCounter(&start);
	Sleep(30);
	if (SleepEx(20, FALSE)) return 2;
	QueryPerformanceCounter(&end);
	if ((end.QuadPart - start.QuadPart) * 1000 < 50 * frequency.QuadPart) return 3;

	HANDLE thread = CreateThread(0, 0, sleeper, 0, 0, 0);
	if (!thread) return 4;
	while (asleep != 1)
		Sleep(1);
	Sleep(20);
	for (int round = 0; round < 20; ++round) {
		if (SuspendThread(thread) != 0) return 5;
#ifdef __x86_64__
		CONTEXT context;
		context.ContextFlags = CONTEXT_CONTROL;
		if (!GetThreadContext(thread, &context) || !context.Rip || !context.Rsp) return 6;
#endif
		if (ResumeThread(thread) != 1) return 7;
		Sleep(1);
	}
	if (WaitForSingleObject(thread, 0) != WAIT_TIMEOUT) return 8;
	if (!TerminateThread(thread, 77)) return 9;
	DWORD code = 0;
	if (WaitForSingleObject(thread, 2000) != WAIT_OBJECT_0 || !GetExitCodeThread(thread, &code) || code != 77) return 10;
	CloseHandle(thread);

	thread = CreateThread(0, 0, alertable, 0, 0, 0);
	if (!thread) return 11;
	while (asleep != 2)
		Sleep(1);
	Sleep(20);
	if (!QueueUserAPC(note_apc, thread, 5)) return 12;
	if (WaitForSingleObject(thread, 2000) != WAIT_OBJECT_0 || !GetExitCodeThread(thread, &code) || code != WAIT_IO_COMPLETION) return 13;
	if (apc_ran != 5) return 14;
	CloseHandle(thread);
	return 0;
}
