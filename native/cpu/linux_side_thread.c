// A thread Linux code starts in the guest, as a driver starts its own: it waits for the first word of its record, then makes system
// calls, while the thread that started it runs Windows code again, and answers in the second word (see linux_side_test.cpp).
#define _GNU_SOURCE
#include <pthread.h>
#include <stdint.h>
#include <unistd.h>

static void *late(void *argument)
{
	volatile uint64_t *const words = argument;
	while (!__atomic_load_n(&words[0], __ATOMIC_ACQUIRE))
		__builtin_ia32_pause();
	uint64_t answer = 0;
	for (int round = 0; round < 64; ++round)
		answer += getpid() == getpid() ? 1 : 0;
	__atomic_store_n(&words[1], answer, __ATOMIC_RELEASE);
	return 0;
}

__attribute__((visibility("default"))) uint64_t raven_start_late_thread(void *words)
{
	pthread_attr_t attributes;
	pthread_t thread;
	pthread_attr_init(&attributes);
	pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
	const int failed = pthread_create(&thread, &attributes, late, words);
	pthread_attr_destroy(&attributes);
	return failed ? 0 : 1;
}
