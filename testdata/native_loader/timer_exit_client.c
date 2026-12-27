#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* A program that ends while its timers are due every millisecond, as one that leaves its timers behind does. No callback may start once
 * the process ends: its thread would wait for the loader lock, which the ending process keeps. */

#define TIMERS 16

static volatile LONG ticks;

static void CALLBACK tick(void *parameter, BOOLEAN fired)
{
	(void)parameter;
	(void)fired;
	InterlockedIncrement(&ticks);
}

int raven_entry(void)
{
	for (int index = 0; index < TIMERS; ++index) {
		HANDLE timer = NULL;
		if (!CreateTimerQueueTimer(&timer, NULL, tick, NULL, 1, 1, WT_EXECUTEDEFAULT))
			return 1;
	}
	for (int tries = 0; tries < 2000 && ticks < TIMERS; ++tries)
		Sleep(1);
	return ticks < TIMERS ? 2 : 0;
}
