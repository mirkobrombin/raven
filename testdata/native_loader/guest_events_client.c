#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static HANDLE ping, pong, mixed, ack, timer;

static DWORD WINAPI ponger(void *parameter)
{
	(void)parameter;
	for (unsigned round = 0; round < 2000; ++round)
		if (WaitForSingleObject(ping, 5000) != WAIT_OBJECT_0 || !SetEvent(pong))
			return 1;
	return 0;
}

static DWORD WINAPI mixed_waiter(void *parameter)
{
	(void)parameter;
	for (unsigned round = 0; round < 200; ++round) {
		HANDLE both[2] = {mixed, timer};
		if (WaitForMultipleObjects(2, both, FALSE, 5000) != WAIT_OBJECT_0 || !SetEvent(ack))
			return 1;
	}
	return 0;
}

static HANDLE many[64], turn_back;

static DWORD WINAPI many_waiter(void *parameter)
{
	const BOOL all = parameter != NULL;
	for (unsigned round = 0; round < 640; ++round) {
		const DWORD got = WaitForMultipleObjects(all ? 5 : 64, many, all, 5000);
		if (got != (all ? 0 : round % 64) || !SetEvent(turn_back))
			return 1;
	}
	return 0;
}

/* Waits for several: any of 64 says which, all of five take each of them, what is not there runs out of time, and a handle that is
 * closed is refused. */
static int several(void)
{
	turn_back = CreateEventW(0, FALSE, FALSE, 0);
	for (int index = 0; index < 64; ++index)
		if (!(many[index] = CreateEventW(0, FALSE, FALSE, 0)) || !SetEvent(many[index]) || !ResetEvent(many[index])) return 0;
	for (int all = 0; all < 2; ++all) {
		HANDLE thread = CreateThread(0, 0, many_waiter, all ? (void *)1 : NULL, 0, 0);
		if (!thread) return 0;
		for (unsigned round = 0; round < 640; ++round) {
			for (int index = 0; index < (all ? 5 : 1); ++index)
				if (!SetEvent(many[all ? index : round % 64])) return 0;
			if (WaitForSingleObject(turn_back, 5000) != WAIT_OBJECT_0) return 0;
		}
		DWORD code = 1;
		if (WaitForSingleObject(thread, 10000) != WAIT_OBJECT_0 || !GetExitCodeThread(thread, &code) || code || !CloseHandle(thread)) return 0;
	}
	if (WaitForMultipleObjects(5, many, FALSE, 0) != WAIT_TIMEOUT || WaitForMultipleObjects(5, many, FALSE, 20) != WAIT_TIMEOUT) return 0;
	if (!SetEvent(many[3]) || WaitForMultipleObjects(5, many, TRUE, 10) != WAIT_TIMEOUT) return 0;
	if (WaitForMultipleObjects(5, many, FALSE, 10) != WAIT_OBJECT_0 + 3) return 0;
	if (!CloseHandle(many[4]) || WaitForMultipleObjects(5, many, FALSE, 10) != WAIT_FAILED || GetLastError() != ERROR_INVALID_HANDLE) return 0;
	return 1;
}

typedef LONG(WINAPI *query_event)(HANDLE, int, void *, ULONG, ULONG *);

/* What NtQueryEvent says of an event: its type (0 manual, 1 automatic), its state and the length, when asked for. */
static int says(query_event query, HANDLE event, LONG type, LONG state)
{
	LONG information[2] = {-1, -1};
	ULONG returned = 0;
	if (query(event, 0, information, sizeof information, &returned) || information[0] != type || information[1] != state || returned != 8)
		return 0;
	information[0] = information[1] = -1;
	return !query(event, 0, information, sizeof information, NULL) && information[0] == type && information[1] == state;
}

/* The questions the guest may answer itself, and those that stay the runtime's: refused ones say why, and change nothing. */
static int questions(void)
{
	static ULONG elsewhere;
	const query_event query = (query_event)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryEvent");
	HANDLE manual = CreateEventW(0, TRUE, FALSE, 0), automatic = CreateEventW(0, FALSE, TRUE, 0), modify = 0;
	LONG information[2] = {7, 7};
	if (!query || !manual || !automatic) return 0;
	for (unsigned round = 0; round < 100; ++round) {
		if (!says(query, manual, 0, 0) || !says(query, automatic, 1, 1) || !SetEvent(manual) || !ResetEvent(automatic)) return 0;
		if (!says(query, manual, 0, 1) || !says(query, automatic, 1, 0) || !ResetEvent(manual) || !SetEvent(automatic)) return 0;
	}
	if (query(manual, 0, information, 4, NULL) != (LONG)0xc0000004 || information[0] != 7 || query(manual, 0, NULL, 8, NULL) != (LONG)0xc0000005)
		return 0;
	if (query(manual, 0, information, 8, &elsewhere) || elsewhere != 8 || information[0]) return 0;
	if (!DuplicateHandle(GetCurrentProcess(), manual, GetCurrentProcess(), &modify, EVENT_MODIFY_STATE, FALSE, 0)) return 0;
	if (!SetEvent(modify) || !SetEvent(modify) || query(modify, 0, information, 8, NULL) != (LONG)0xc0000022) return 0;
	if (!says(query, manual, 0, 1) || !CloseHandle(modify) || !CloseHandle(manual)) return 0;
	return query(manual, 0, information, 8, NULL) == (LONG)0xc0000008 && CloseHandle(automatic);
}

static int joined(HANDLE thread)
{
	DWORD code = 1;
	return WaitForSingleObject(thread, 10000) == WAIT_OBJECT_0 && GetExitCodeThread(thread, &code) && code == 0 && CloseHandle(thread);
}

/* SetEvent and ResetEvent as the guest makes them itself where the runtime lets it (native/nt/guest_events.h), against what Windows
 * answers: a set wakes another thread's wait, the state is what the last call left, a closed handle fails and a handle value used again
 * names the new event, and a wait the runtime looks at by itself still ends. */
int raven_entry(void)
{
	ping = CreateEventW(0, FALSE, FALSE, 0);
	pong = CreateEventW(0, FALSE, FALSE, 0);
	HANDLE thread = CreateThread(0, 0, ponger, 0, 0, 0);
	if (!ping || !pong || !thread) return 1;
	for (unsigned round = 0; round < 2000; ++round)
		if (!SetEvent(ping) || WaitForSingleObject(pong, 5000) != WAIT_OBJECT_0) return 2;
	if (!joined(thread)) return 3;

	HANDLE manual = CreateEventW(0, TRUE, FALSE, 0);
	for (unsigned round = 0; round < 100; ++round) {
		if (!SetEvent(manual) || WaitForSingleObject(manual, 0) != WAIT_OBJECT_0 || WaitForSingleObject(manual, 0) != WAIT_OBJECT_0) return 4;
		if (!ResetEvent(manual) || WaitForSingleObject(manual, 0) != WAIT_TIMEOUT) return 5;
	}
	const HANDLE closed = manual;
	if (!CloseHandle(manual)) return 6;
	SetLastError(0);
	if (SetEvent(closed) || GetLastError() != ERROR_INVALID_HANDLE) return 7;
	for (unsigned round = 0; round < 50; ++round) {
		HANDLE first = CreateEventW(0, TRUE, FALSE, 0);
		if (!first || !SetEvent(first) || !SetEvent(first) || !CloseHandle(first)) return 8;
		HANDLE second = CreateEventW(0, TRUE, FALSE, 0);
		if (!second || WaitForSingleObject(second, 0) != WAIT_TIMEOUT || !SetEvent(second)) return 9;
		if (WaitForSingleObject(second, 0) != WAIT_OBJECT_0 || !ResetEvent(second) || WaitForSingleObject(second, 0) != WAIT_TIMEOUT) return 10;
		if (!CloseHandle(second)) return 11;
	}

	timer = CreateWaitableTimerW(0, TRUE, 0);
	mixed = CreateEventW(0, FALSE, FALSE, 0);
	ack = CreateEventW(0, FALSE, FALSE, 0);
	if (!timer || !mixed || !ack || !SetEvent(mixed) || !ResetEvent(mixed)) return 12;
	thread = CreateThread(0, 0, mixed_waiter, 0, 0, 0);
	if (!thread) return 13;
	for (unsigned round = 0; round < 200; ++round)
		if (!SetEvent(mixed) || WaitForSingleObject(ack, 5000) != WAIT_OBJECT_0) return 14;
	if (!joined(thread)) return 15;
	if (!questions()) return 16;
	if (!several()) return 17;
	HANDLE counted = CreateSemaphoreW(0, 1, 300, 0);
	for (LONG round = 0, previous = -1; round < 100; ++round)
		if (!ReleaseSemaphore(counted, 2, &previous) || previous != 1 + round * 2) return 18;
	LONG kept = 7;
	if (ReleaseSemaphore(counted, 200, &kept) || GetLastError() != ERROR_TOO_MANY_POSTS || kept != 7 || !CloseHandle(counted)) return 19;

	return 0;
}
