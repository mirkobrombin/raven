#include <windows.h>

/* Threads killed while they sleep, wait, compute or call the system, at ever different moments: each one is over for who waits for it, with
 * the code it was killed with. The exit code tells the round that failed. */
static volatile LONG started;
static HANDLE never;

static DWORD WINAPI sleeping(void *argument)
{
	InterlockedIncrement(&started);
	Sleep(INFINITE);
	return 0;
}

static DWORD WINAPI waiting(void *argument)
{
	InterlockedIncrement(&started);
	WaitForSingleObject(never, INFINITE);
	return 0;
}

static DWORD WINAPI computing(void *argument)
{
	InterlockedIncrement(&started);
	for (;;)
		YieldProcessor();
}

static DWORD WINAPI calling(void *argument)
{
	InterlockedIncrement(&started);
	for (;;)
		GetFileAttributesW(L"C:\\");
}

int raven_entry(void)
{
	const LPTHREAD_START_ROUTINE kinds[] = {sleeping, waiting, computing, calling};
	int round;

	never = CreateEventW(NULL, TRUE, FALSE, NULL);
	for (round = 0; round < 200; ++round) {
		volatile int delay = (round * 7919) % 40000;
		HANDLE thread;
		DWORD code;

		started = 0;
		if (!(thread = CreateThread(NULL, 0, kinds[round % 4], NULL, 0, NULL)))
			return 1000 + round;
		while (round % 3 && !started)
			SwitchToThread();
		while (delay)
			--delay;
		if (!TerminateThread(thread, 9))
			return 2000 + round;
		if (WaitForSingleObject(thread, 5000) != WAIT_OBJECT_0)
			return 3000 + round;
		if (!GetExitCodeThread(thread, &code) || code != 9)
			return 4000 + round;
		CloseHandle(thread);
	}
	return 0;
}
