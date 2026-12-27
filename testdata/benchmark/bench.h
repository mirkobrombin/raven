/* What the programs scripts/benchmark-suite.py runs share: a clock, and one line "bench NAME NANOSECONDS" per kind of operation, the time
 * one of them took, with one decimal. The last line is "bench done", or "bench failed STEP ERROR" when a step did not do its work. */
#ifndef RAVEN_BENCH_H
#define RAVEN_BENCH_H

#include <windows.h>

static LONGLONG bench_now(void)
{
	LARGE_INTEGER value;
	QueryPerformanceCounter(&value);
	return value.QuadPart;
}

static void bench_write(const char *text)
{
	DWORD written;
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, (DWORD)lstrlenA(text), &written, NULL);
}

static void bench_report(const char *name, LONGLONG start, unsigned operations)
{
	const LONGLONG ticks = bench_now() - start;
	LARGE_INTEGER frequency;
	QueryPerformanceFrequency(&frequency);
	/* An operation takes less than 0.4 seconds, so 32 bits hold its tenths of a nanosecond. */
	const unsigned long tenths = (unsigned long)((double)ticks * 1e10 / (double)frequency.QuadPart / operations);
	char line[96];
	wsprintfA(line, "bench %s %lu.%lu\n", name, tenths / 10, tenths % 10);
	bench_write(line);
}

static void bench_check(const char *step, BOOL worked)
{
	if (worked)
		return;
	const DWORD error = GetLastError();
	char line[96];
	wsprintfA(line, "bench failed %s %lu\n", step, error);
	bench_write(line);
	ExitProcess(1);
}

static void bench_done(void)
{
	bench_write("bench done\n");
	ExitProcess(0);
}

#endif
