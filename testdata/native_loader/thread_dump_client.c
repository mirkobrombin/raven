#include <windows.h>

// A thread that waits on an event nobody sets while the main thread sleeps: the thread dump taken meanwhile must say where each
// guest task is blocked. Returns 0, or the number of the step that failed.
static DWORD WINAPI wait_forever(void *event)
{
	WaitForSingleObject(event, INFINITE);
	return 0;
}

int raven_entry(void)
{
	HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (!event)
		return 1;
	HANDLE thread = CreateThread(NULL, 0, wait_forever, event, 0, NULL);
	if (!thread)
		return 2;
	Sleep(4000);
	SetEvent(event);
	if (WaitForSingleObject(thread, 5000) != WAIT_OBJECT_0)
		return 3;
	return 0;
}
