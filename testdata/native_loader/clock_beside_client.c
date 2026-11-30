// Two threads read the clocks at once, as a game's threads time their frames: the system time as a file time, precise and not, as a
// date, and the tick counts. Each reading is no earlier than the one before it, and the two forms of the time agree. In parallel mode
// none of these readings takes the turn. The exit code names the first check that failed.
#include <windows.h>

#define ROUNDS 2000

static volatile LONG failed;

static ULONGLONG file_time(void (WINAPI *read)(LPFILETIME))
{
	FILETIME now;
	read(&now);
	return (ULONGLONG)now.dwHighDateTime << 32 | now.dwLowDateTime;
}

static DWORD WINAPI reader(LPVOID unused)
{
	(void)unused;
	ULONGLONG last = 0, last_precise = 0, last_ticks = 0;
	for (int round = 0; round < ROUNDS; ++round) {
		const ULONGLONG coarse = file_time(GetSystemTimeAsFileTime), precise = file_time(GetSystemTimePreciseAsFileTime);
		const ULONGLONG ticks = GetTickCount64();
		if (coarse < last || precise < last_precise || ticks < last_ticks) {
			InterlockedCompareExchange(&failed, 1, 0);
			return 1;
		}
		last = coarse;
		last_precise = precise;
		last_ticks = ticks;
		if ((DWORD)ticks - GetTickCount() > 1000) {
			InterlockedCompareExchange(&failed, 2, 0);
			return 1;
		}
		// The date names the same moment, to the second.
		SYSTEMTIME date;
		FILETIME back;
		GetSystemTime(&date);
		const ULONGLONG after = file_time(GetSystemTimeAsFileTime);
		if (!SystemTimeToFileTime(&date, &back)) {
			InterlockedCompareExchange(&failed, 3, 0);
			return 1;
		}
		const ULONGLONG dated = (ULONGLONG)back.dwHighDateTime << 32 | back.dwLowDateTime;
		if (dated + 10000000 < last || dated > after + 10000000) {
			InterlockedCompareExchange(&failed, 4, 0);
			return 1;
		}
	}
	return 0;
}

int raven_entry(void)
{
	HANDLE other = CreateThread(NULL, 0, reader, NULL, 0, NULL);
	if (!other)
		return 10;
	reader(NULL);
	if (WaitForSingleObject(other, 30000) != WAIT_OBJECT_0)
		return 11;
	CloseHandle(other);
	return (int)failed;
}
