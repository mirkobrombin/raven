// With one guest thread running at a time, a thread that has just started another goes on with what follows before the new one
// runs, as on Windows where the new thread takes a while to start: libraries count on it (DXVK starts its queue threads before it
// sets the fields they read first). The main thread first computes alone for longer than a time slice, then starts the reader and at
// once raises the flag the reader looks at, many times over. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static volatile LONG raised;
static volatile LONG seen = -1;

static DWORD WINAPI reader(void *unused)
{
	seen = raised;
	return 0;
}

int raven_entry(void)
{
	for (int round = 0; round < 50; round++) {
		raised = 0;
		seen = -1;
		const unsigned long long began = __builtin_ia32_rdtsc();
		while (__builtin_ia32_rdtsc() - began < 40000000ULL)
			;
		HANDLE thread = CreateThread(NULL, 0, reader, NULL, 0, NULL);
		raised = 1;
		if (!thread)
			return 1;
		if (WaitForSingleObject(thread, 10000) != WAIT_OBJECT_0)
			return 2;
		CloseHandle(thread);
		if (seen == -1)
			return 3;
		if (seen != 1)
			return 4;
	}
	return 0;
}
