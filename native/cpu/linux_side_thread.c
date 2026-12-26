// A thread Linux code starts in the guest, as a driver starts its own: it waits for the first word of its record, then makes system
// calls, while the thread that started it runs Windows code again, and answers in the second word (see linux_side_test.cpp).
// And a lock with priority inheritance, as NVIDIA's driver uses, that a guest thread hands to such a thread.
#define _GNU_SOURCE
#include <pthread.h>
#include <stdint.h>
#include <time.h>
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

struct handover {
	pthread_mutex_t lock;
	uint32_t taken;
};

static void *take_lock(void *argument)
{
	struct handover *const handover = argument;
	pthread_mutex_lock(&handover->lock);
	__atomic_store_n(&handover->taken, 1, __ATOMIC_RELEASE);
	return 0;
}

// The kernel hands the lock over only for the task whose number the lock holds. Answers 1 when the waiting thread got it.
__attribute__((visibility("default"))) uint64_t raven_hand_over_lock(void *unused)
{
	(void)unused;
	static struct handover handover;
	const struct timespec slice = {0, 5000000};
	pthread_mutexattr_t attributes;
	pthread_t thread;
	pthread_mutexattr_init(&attributes);
	pthread_mutexattr_setprotocol(&attributes, PTHREAD_PRIO_INHERIT);
	pthread_mutex_init(&handover.lock, &attributes);
	pthread_mutex_lock(&handover.lock);
	if (pthread_create(&thread, 0, take_lock, &handover))
		return 0;
	pthread_detach(thread);
	// The kernel sets the word's top bit, FUTEX_WAITERS, once the thread waits.
	for (int look = 0; look < 400 && __atomic_load_n(&handover.lock.__data.__lock, __ATOMIC_ACQUIRE) >= 0; ++look)
		nanosleep(&slice, 0);
	pthread_mutex_unlock(&handover.lock);
	for (int look = 0; look < 400 && !__atomic_load_n(&handover.taken, __ATOMIC_ACQUIRE); ++look)
		nanosleep(&slice, 0);
	return __atomic_load_n(&handover.taken, __ATOMIC_ACQUIRE);
}
