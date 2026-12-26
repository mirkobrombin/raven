// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// The threads of the C++ library of Visual C++ 2012 and 2013. A mutex and a condition are pointers there, and every function takes the address
// of that pointer.

#include <Windows.h>
#include <process.h>
#include <stdio.h>
#include <stdlib.h>

namespace {

enum Result { success, no_memory, timed_out, busy, failed };
enum Kind { plain = 1, recursive = 0x100 };

// One thread owns the mutex while the count is above zero; the others wait on `freed`.
struct Mutex {
	int kind;
	SRWLOCK guard;
	CONDITION_VARIABLE freed;
	DWORD owner;
	int count;
};

// `guard` is held between giving the mutex back and going to sleep, so a signal sent in between is not lost.
struct Condition {
	SRWLOCK guard;
	CONDITION_VARIABLE signalled;
};

struct Time {
	long long seconds;
	long nanoseconds;
};

struct Leaving {
	Leaving *next;
	DWORD thread;
	Condition **condition;
	Mutex **mutex;
	int *done;
};

SRWLOCK leaving_lock = SRWLOCK_INIT;
Leaving *leaving;

constexpr int most_slots = 1088, destructor_rounds = 4;
void(__cdecl *slot_destructors[most_slots])(void *);

}

extern "C" {

long __cdecl _Xtime_diff_to_millis(const Time *until);

int __cdecl _Mtx_init(Mutex **mutex, int kind)
{
	*mutex = static_cast<Mutex *>(calloc(1, sizeof(Mutex)));
	if (!*mutex)
		return no_memory;
	(*mutex)->kind = kind;
	return success;
}

void __cdecl _Mtx_destroy(Mutex **mutex)
{
	free(*mutex);
}

static int lock_mutex(Mutex *mutex, const Time *until, bool wait)
{
	const DWORD self = GetCurrentThreadId();
	int result = success;
	AcquireSRWLockExclusive(&mutex->guard);
	if (mutex->count && mutex->owner == self) {
		// Locking a plain mutex again is an error of the program, which the library lets pass.
		if (!(mutex->kind & recursive) && mutex->kind != plain)
			result = busy;
	} else {
		while (mutex->count && result == success) {
			const DWORD time = until ? static_cast<DWORD>(_Xtime_diff_to_millis(until)) : INFINITE;
			if (!wait)
				result = busy;
			else if (!time)
				result = timed_out;
			else
				SleepConditionVariableSRW(&mutex->freed, &mutex->guard, time, 0);
		}
	}
	if (result == success) {
		mutex->owner = self;
		++mutex->count;
	}
	ReleaseSRWLockExclusive(&mutex->guard);
	return result;
}

int __cdecl _Mtx_lock(Mutex **mutex)
{
	return lock_mutex(*mutex, nullptr, true);
}

int __cdecl _Mtx_trylock(Mutex **mutex)
{
	return lock_mutex(*mutex, nullptr, false);
}

int __cdecl _Mtx_timedlock(Mutex **mutex, const Time *until)
{
	return lock_mutex(*mutex, until, true);
}

int __cdecl _Mtx_unlock(Mutex **mutex)
{
	AcquireSRWLockExclusive(&(*mutex)->guard);
	const bool free_now = !--(*mutex)->count;
	if (free_now)
		(*mutex)->owner = 0;
	ReleaseSRWLockExclusive(&(*mutex)->guard);
	if (free_now)
		WakeConditionVariable(&(*mutex)->freed);
	return success;
}

int __cdecl _Mtx_current_owns(Mutex **mutex)
{
	return (*mutex)->count && (*mutex)->owner == GetCurrentThreadId();
}

void *__cdecl _Mtx_getconcrtcs(Mutex **mutex)
{
	return &(*mutex)->guard;
}

void __cdecl _Mtx_clear_owner(Mutex **mutex)
{
	(*mutex)->owner = 0;
	--(*mutex)->count;
}

void __cdecl _Mtx_reset_owner(Mutex **mutex)
{
	(*mutex)->owner = GetCurrentThreadId();
	++(*mutex)->count;
}

int __cdecl _Cnd_init(Condition **condition)
{
	*condition = static_cast<Condition *>(calloc(1, sizeof(Condition)));
	return *condition ? success : no_memory;
}

void __cdecl _Cnd_destroy(Condition **condition)
{
	if (condition)
		free(*condition);
}

static int wait_condition(Condition *condition, Mutex **mutex, const Time *until)
{
	int result = success;
	AcquireSRWLockExclusive(&condition->guard);
	_Mtx_unlock(mutex);
	const DWORD time = until ? static_cast<DWORD>(_Xtime_diff_to_millis(until)) : INFINITE;
	if (!SleepConditionVariableSRW(&condition->signalled, &condition->guard, time, 0))
		result = timed_out;
	ReleaseSRWLockExclusive(&condition->guard);
	_Mtx_lock(mutex);
	return result;
}

int __cdecl _Cnd_wait(Condition **condition, Mutex **mutex)
{
	return wait_condition(*condition, mutex, nullptr);
}

int __cdecl _Cnd_timedwait(Condition **condition, Mutex **mutex, const Time *until)
{
	return wait_condition(*condition, mutex, until);
}

int __cdecl _Cnd_signal(Condition **condition)
{
	AcquireSRWLockExclusive(&(*condition)->guard);
	ReleaseSRWLockExclusive(&(*condition)->guard);
	WakeConditionVariable(&(*condition)->signalled);
	return success;
}
