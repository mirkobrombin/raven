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

int __cdecl _Cnd_broadcast(Condition **condition)
{
	AcquireSRWLockExclusive(&(*condition)->guard);
	ReleaseSRWLockExclusive(&(*condition)->guard);
	WakeAllConditionVariable(&(*condition)->signalled);
	return success;
}

void __cdecl _Cnd_register_at_thread_exit(Condition **condition, Mutex **mutex, int *done)
{
	const auto added = static_cast<Leaving *>(malloc(sizeof(Leaving)));
	if (!added)
		return;
	AcquireSRWLockExclusive(&leaving_lock);
	*added = {leaving, GetCurrentThreadId(), condition, mutex, done};
	leaving = added;
	ReleaseSRWLockExclusive(&leaving_lock);
}

// Takes the first entry out that is of the thread, or of the mutex when one is given.
static Leaving *take_leaving(Mutex **mutex, DWORD thread)
{
	Leaving *taken = nullptr;
	AcquireSRWLockExclusive(&leaving_lock);
	for (Leaving **link = &leaving; *link; link = &(*link)->next) {
		if (mutex ? (*link)->mutex != mutex : (*link)->thread != thread)
			continue;
		taken = *link;
		*link = taken->next;
		break;
	}
	ReleaseSRWLockExclusive(&leaving_lock);
	return taken;
}

void __cdecl _Cnd_unregister_at_thread_exit(Mutex **mutex)
{
	while (const auto taken = take_leaving(mutex, 0))
		free(taken);
}

void __cdecl _Cnd_do_broadcast_at_thread_exit(void)
{
	while (const auto taken = take_leaving(nullptr, GetCurrentThreadId())) {
		if (taken->done)
			*taken->done = 1;
		_Mtx_unlock(taken->mutex);
		_Cnd_broadcast(taken->condition);
		free(taken);
	}
}

int __cdecl _Tss_create(int *slot, void(__cdecl *destructor)(void *))
{
	const DWORD given = TlsAlloc();
	if (given == TLS_OUT_OF_INDEXES)
		return failed;
	if (given >= most_slots) {
		TlsFree(given);
		return failed;
	}
	slot_destructors[given] = destructor;
	*slot = static_cast<int>(given);
	return success;
}

int __cdecl _Tss_delete(int slot)
{
	slot_destructors[slot] = nullptr;
	return TlsFree(static_cast<DWORD>(slot)) ? success : failed;
}

int __cdecl _Tss_set(int slot, void *value)
{
	return TlsSetValue(static_cast<DWORD>(slot), value) ? success : failed;
}

void *__cdecl _Tss_get(int slot)
{
	return TlsGetValue(static_cast<DWORD>(slot));
}

// A destructor may fill a slot again, so the slots are gone through more than once, and no more than a few times.
void raven_threads_detached(void)
{
	bool again = true;
	for (int round = 0; again && round < destructor_rounds; ++round) {
		again = false;
		for (int slot = 0; slot < most_slots; ++slot) {
			void *const value = slot_destructors[slot] ? TlsGetValue(static_cast<DWORD>(slot)) : nullptr;
			if (!value)
				continue;
			TlsSetValue(static_cast<DWORD>(slot), nullptr);
			slot_destructors[slot](value);
			again = true;
		}
	}
}

// Zero while nobody ran the function, one while a thread runs it, two when it is done. A function that throws has not run.
static SRWLOCK once_guard = SRWLOCK_INIT;
static CONDITION_VARIABLE once_changed = CONDITION_VARIABLE_INIT;

static void set_once(int *once, int state)
{
	AcquireSRWLockExclusive(&once_guard);
	*once = state;
	ReleaseSRWLockExclusive(&once_guard);
	WakeAllConditionVariable(&once_changed);
}

void __cdecl _Call_onceEx(int *once, void(__cdecl *function)(void *), void *argument)
{
	AcquireSRWLockExclusive(&once_guard);
	while (*once == 1)
		SleepConditionVariableSRW(&once_changed, &once_guard, INFINITE, 0);
	const bool first = !*once;
	if (first)
		*once = 1;
	ReleaseSRWLockExclusive(&once_guard);
	if (!first)
		return;
	try {
		function(argument);
	} catch (...) {
		set_once(once, 0);
		throw;
	}
	set_once(once, 2);
}

static void __cdecl call_plain(void *function)
{
	reinterpret_cast<void(__cdecl *)(void)>(function)();
}

void __cdecl _Call_once(int *once, void(__cdecl *function)(void))
{
	_Call_onceEx(once, call_plain, reinterpret_cast<void *>(function));
}

void __cdecl _Once(int *once, void(__cdecl *function)(void))
{
	_Call_once(once, function);
}

struct Callable {
	virtual void call() = 0;
};

void __cdecl _Do_call(Callable *callable)
{
	callable->call();
}

struct ThreadId {
	void *handle;
	unsigned id;
};

[[noreturn]] void __cdecl _Thrd_abort(const char *text)
{
	fputs(text, stderr);
	fputc('\n', stderr);
	abort();
}

int __cdecl _Thrd_lt(ThreadId left, ThreadId right)
{
	return left.id < right.id;
}

int __cdecl _Thrd_start(ThreadId *thread, unsigned(__stdcall *function)(void *), void *argument)
{
	thread->handle = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, function, argument, 0, &thread->id));
	return thread->handle ? success : failed;
}

// The new thread has read its argument before the function that made it returns.
struct NewThread {
	int(__cdecl *function)(void *);
	void *argument;
	HANDLE begun;
};

static unsigned __stdcall run_thread(void *data)
{
	const NewThread thread = *static_cast<NewThread *>(data);
	SetEvent(thread.begun);
	const int result = thread.function(thread.argument);
	_Cnd_do_broadcast_at_thread_exit();
	return static_cast<unsigned>(result);
}

int __cdecl _Thrd_create(ThreadId *thread, int(__cdecl *function)(void *), void *argument)
{
	NewThread data{function, argument, CreateEventW(nullptr, TRUE, FALSE, nullptr)};
	if (!data.begun)
		return no_memory;
	const int result = _Thrd_start(thread, run_thread, &data);
	if (result == success)
		WaitForSingleObject(data.begun, INFINITE);
	CloseHandle(data.begun);
	return result;
}

int __cdecl _Thrd_join(ThreadId thread, int *result)
{
	DWORD code = 0;
	if (WaitForSingleObject(thread.handle, INFINITE) == WAIT_FAILED || !GetExitCodeThread(thread.handle, &code))
		return failed;
	if (result)
		*result = static_cast<int>(code);
	return CloseHandle(thread.handle) ? success : failed;
}

int __cdecl _Thrd_detach(ThreadId thread)
{
	return CloseHandle(thread.handle) ? success : failed;
}

[[noreturn]] void __cdecl _Thrd_exit(int result)
{
	_endthreadex(static_cast<unsigned>(result));
	__assume(0);
}

void __cdecl _Thrd_sleep(const Time *until)
{
	for (long left = _Xtime_diff_to_millis(until); left > 0; left = _Xtime_diff_to_millis(until))
		Sleep(static_cast<DWORD>(left));
}

void __cdecl _Thrd_yield()
{
	SwitchToThread();
}

int __cdecl _Thrd_equal(ThreadId left, ThreadId right)
{
	return left.id == right.id;
}

ThreadId __cdecl _Thrd_current()
{
	return {nullptr, GetCurrentThreadId()};
}

unsigned __cdecl _Thrd_id()
{
	return GetCurrentThreadId();
}

unsigned __cdecl _Thrd_hardware_concurrency()
{
	SYSTEM_INFO system;
	GetNativeSystemInfo(&system);
	return system.dwNumberOfProcessors;
}

}

struct _Thrd_imp_t;

namespace std {

// What a thread object of the program derives from: the new thread runs _Go, which calls _Release once it has its copy of the arguments.
class __declspec(dllexport) _Pad {
public:
	_Pad();
	_Pad(const _Pad &) = default;
	_Pad &operator=(const _Pad &) = default;
	~_Pad();
	void _Launch(::_Thrd_imp_t *thread);
	void _Release();
	virtual unsigned _Go() = 0;

private:
	Condition *condition;
	Mutex *mutex;
	bool launched;
};

_Pad::_Pad() : launched(false)
{
	_Cnd_init(&condition);
	_Mtx_init(&mutex, plain);
	_Mtx_lock(&mutex);
}

_Pad::~_Pad()
{
	_Mtx_unlock(&mutex);
	_Mtx_destroy(&mutex);
	_Cnd_destroy(&condition);
}

static unsigned __stdcall run_pad(void *pad)
{
	return static_cast<_Pad *>(pad)->_Go();
}

__declspec(dllimport) void __cdecl _Throw_C_error(int code);

void _Pad::_Launch(::_Thrd_imp_t *thread)
{
	if (const int result = _Thrd_start(reinterpret_cast<ThreadId *>(thread), run_pad, this))
		_Throw_C_error(result);
	while (!launched)
		_Cnd_wait(&condition, &mutex);
}

void _Pad::_Release()
{
	_Mtx_lock(&mutex);
	launched = true;
	_Cnd_signal(&condition);
	_Mtx_unlock(&mutex);
}

}
