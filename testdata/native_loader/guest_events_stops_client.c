#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static HANDLE flicker;
static void say(const char *text)
{
	DWORD written = 0;
	const char *end = text;
	while (*end) ++end;
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, (DWORD)(end - text), &written, 0);
}

static volatile LONG stop_flicker;

static DWORD WINAPI flickerer(void *parameter)
{
	(void)parameter;
	while (!stop_flicker)
		if (!SetEvent(flicker) || !ResetEvent(flicker))
			return 1;
	return 0;
}

static HANDLE several[3];

static DWORD WINAPI several_waiter(void *parameter)
{
	(void)parameter;
	while (!stop_flicker)
		if (WaitForMultipleObjects(3, several, FALSE, 1) == WAIT_FAILED)
			return 1;
	return 0;
}

/* The same for a thread that waits for several events, whose handles are made and closed meanwhile. Returns 0 or the step that failed. */
static int stops_several(void)
{
	stop_flicker = 0;
	for (int index = 0; index < 3; ++index)
		if (!(several[index] = CreateEventW(0, FALSE, FALSE, 0)) || !SetEvent(several[index]) || !ResetEvent(several[index])) return 1;
	for (unsigned round = 0; round < 40; ++round) {
		if (round % 10 == 0) say("stops: several\n");
		HANDLE thread = CreateThread(0, 0, several_waiter, 0, 0, 0), other = CreateEventW(0, TRUE, FALSE, 0);
		if (!thread || !other) return 2;
		for (unsigned step = 0; step < 20; ++step) {
			if (!SetEvent(several[step % 3])) return 3;
			if (SuspendThread(thread) == (DWORD)-1) return 4;
			if (!SetEvent(other)) return 5;
			if (!ResetEvent(several[(step + 1) % 3])) return 6;
			if (ResumeThread(thread) == (DWORD)-1) return 7;
		}
		if (!TerminateThread(thread, 0)) return 8;
		if (WaitForSingleObject(thread, 5000) != WAIT_OBJECT_0) return 9;
		if (!CloseHandle(thread) || !CloseHandle(other)) return 10;
	}
	say("stops: closing\n");
	for (int index = 0; index < 3; ++index)
		if (!CloseHandle(several[index])) return 11;
	return 0;
}

/* A thread the runtime stops or ends in the middle of the sets and resets it makes itself (native/nt/guest_events.h) leaves the event
 * usable: waits the runtime looks at by itself hold the event back from the guest, which waits for no thread stopped there. */
int raven_entry(void)
{
	HANDLE timer = CreateWaitableTimerW(0, TRUE, 0);
	flicker = CreateEventW(0, TRUE, FALSE, 0);
	HANDLE thread = CreateThread(0, 0, flickerer, 0, 0, 0);
	if (!timer || !flicker || !thread) return 1;
	HANDLE quiet = CreateEventW(0, TRUE, FALSE, 0);
	if (!quiet || !SetEvent(quiet) || !ResetEvent(quiet)) return 62;
	say("stops: start\n");
	for (unsigned round = 0; round < 300; ++round) {
		if (round % 50 == 0) say("stops: round\n");
		if (SuspendThread(thread) == (DWORD)-1) return 2;
		HANDLE both[2] = {flicker, timer};
		const DWORD looked = WaitForMultipleObjects(2, both, FALSE, 1);
		if (looked != WAIT_OBJECT_0 && looked != WAIT_TIMEOUT) return 3;
		if (ResumeThread(thread) == (DWORD)-1) return 4;
	}
	say("stops: suspend loop done\n");
	InterlockedExchange(&stop_flicker, 1);
	DWORD code = 1;
	if (WaitForSingleObject(thread, 10000) != WAIT_OBJECT_0 || !GetExitCodeThread(thread, &code) || code || !CloseHandle(thread)) return 5;
	say("stops: first thread joined\n");
	// Ended at a random point of its sets many times over, one of them lands in the middle of one.
	for (unsigned ending = 0; ending < 50; ++ending) {
		stop_flicker = 0;
		thread = CreateThread(0, 0, flickerer, 0, 0, 0);
		if (!thread) return 6;
		Sleep(2);
		if (ending % 10 == 0) say("stops: terminating\n");
		if (!TerminateThread(thread, 0) || WaitForSingleObject(thread, 5000) != WAIT_OBJECT_0 || !CloseHandle(thread)) return 7;
		HANDLE both[2] = {flicker, timer};
		const DWORD looked = WaitForMultipleObjects(2, both, FALSE, 1);
		if (looked != WAIT_OBJECT_0 && looked != WAIT_TIMEOUT) return 8;
		HANDLE still[2] = {quiet, timer};
		if (WaitForMultipleObjects(2, still, FALSE, 1) != WAIT_TIMEOUT) return 60;
		const unsigned mode = ending % 4;
		if (mode & 1) Sleep(5);
		if (mode & 2) say("stops: line\n");
		const BOOL set_quiet = SetEvent(quiet), set_flicker = SetEvent(flicker);
		const DWORD flicker_first = WaitForSingleObject(flicker, 0), quiet_first = WaitForSingleObject(quiet, 0);
		if (flicker_first || quiet_first || set_quiet != 1 || set_flicker != 1) {
			const DWORD flicker_later = WaitForSingleObject(flicker, 50), quiet_later = WaitForSingleObject(quiet, 0);
			const BOOL again = SetEvent(flicker);
			const DWORD flicker_again = WaitForSingleObject(flicker, 0);
			char line[200];
			wsprintfA(line, "diag: ending %u mode %u looked %lx set %d/%d first %lx/%lx later %lx/%lx again %d %lx\n", ending, mode, looked,
				set_flicker, set_quiet, flicker_first, quiet_first, flicker_later, quiet_later, again, flicker_again);
			say(line);
		}
		if (!ResetEvent(flicker) || !ResetEvent(quiet)) return 61;
	}
	say("stops: terminated\n");
	const BOOL set = SetEvent(flicker);
	const DWORD first = WaitForSingleObject(flicker, 0), second = WaitForSingleObject(flicker, 0);
	if (!set || first) {
		const DWORD third = WaitForSingleObject(flicker, 50);
		const BOOL again = SetEvent(flicker);
		const DWORD fourth = WaitForSingleObject(flicker, 0);
		char line[160];
		wsprintfA(line, "diag: set %d first %lx second %lx third %lx again %d fourth %lx\n", set, first, second, third, again, fourth);
		say(line);
		return 9;
	}
	const int step = stops_several();
	if (step) return 10 + step;
	say("stops: done\n");
	return 0;
}
