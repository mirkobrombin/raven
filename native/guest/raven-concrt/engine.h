// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// The parts of the Concurrency Runtime that its locks, tasks and schedulers share: what a thread is to the runtime, how it waits, and the
// threads that work for a scheduler. The classes themselves are declared by the compiler's own headers.

#pragma once

#include <Windows.h>
// The name of a macro without meaning today, and of members of the runtime.
#undef Yield

#include <concrt.h>
#include <concrtrm.h>

#include <exception>
#include <new>
#include <stdexcept>

namespace raven {

class Engine;

// What a task collection keeps in each of its forms. Programs hold these objects themselves and set the first values in their own code.
struct Collection {
	Collection *parent;
	LONG depth;
	void *token;
	void *owner;
	volatile LONG pending;
	volatile LONG waiting;
	void *volatile outcome;
	struct Waiter *waiters;
};

// A thread that waits until another sets `ready`.
struct Waiter {
	class ThreadContext *context;
	Waiter *next;
	volatile LONG ready;
};

struct SchedulerLink {
	Engine *engine;
	SchedulerLink *next;
};

// A context is a thread. They are used again for later threads and never freed, so that waking one that has just gone does no harm.
class ThreadContext : public Concurrency::Context {
public:
	unsigned int GetId() const override;
	unsigned int GetVirtualProcessorId() const override;
	unsigned int GetScheduleGroupId() const override;
	void Unblock() override;
	bool IsSynchronouslyBlocked() const override;
	~ThreadContext() override = default;

	void block();
	// Waits until the waiter is told, and says false when the time was over before.
	bool wait(Waiter &waiter, DWORD milliseconds);
	static void tell(Waiter &waiter);

	unsigned int id = 0;
	unsigned int group = 0;
	unsigned int processor = UINT_MAX;
	HANDLE gate = nullptr;
	volatile LONG blocked = 0;
	Collection *collection = nullptr;
	SchedulerLink *schedulers = nullptr;
	Engine *worker_of = nullptr;
	size_t inline_depth = 0;
	ThreadContext *next_free = nullptr;
};

ThreadContext *current_context();
ThreadContext *known_context();
void leave_thread();

struct Job {
	Job *previous;
	Job *next;
	void(__cdecl *function)(void *);
	void *data;
	Collection *collection;
	unsigned int group;
};

// A scheduler: a queue of jobs and the threads that take them. As many run at once as it has processors, and one that waits makes room for
// another, so that tasks waiting for each other always come to an end.
class Engine : public Concurrency::Scheduler {
public:
	explicit Engine(const Concurrency::SchedulerPolicy &policy);
	unsigned int Id() const override;
	unsigned int GetNumberOfVirtualProcessors() const override;
	Concurrency::SchedulerPolicy GetPolicy() const override;
	unsigned int Reference() override;
	unsigned int Release() override;
	void RegisterShutdownEvent(HANDLE event) override;
	void Attach() override;
	Concurrency::ScheduleGroup *CreateScheduleGroup() override;
	Concurrency::ScheduleGroup *CreateScheduleGroup(Concurrency::location &placement) override;
	void ScheduleTask(Concurrency::TaskProc function, void *data) override;
	void ScheduleTask(Concurrency::TaskProc function, void *data, Concurrency::location &placement) override;
	bool IsAvailableLocation(const Concurrency::location &placement) const override;
	~Engine() override;

	void submit(void(__cdecl *function)(void *), void *data, Collection *collection, unsigned int group);
	// Takes the newest job of a collection that no thread has begun, for the thread that waits for the collection.
	Job *take(const Collection *collection);
	void begin_wait();
	void end_wait();
	void oversubscribe(int change);

private:
	static DWORD WINAPI run(void *data);
	void work(ThreadContext &context);
	void unlink(Job *job);
	void start_or_wake();
	void close_when_done();

	Concurrency::SchedulerPolicy policy_;
	unsigned int id_;
	unsigned int processors_;
	volatile LONG references_ = 1;
	SRWLOCK lock_ = SRWLOCK_INIT;
	CONDITION_VARIABLE more_ = CONDITION_VARIABLE_INIT;
	Job *first_ = nullptr;
	Job *last_ = nullptr;
	int running_ = 0;
	int idle_ = 0;
	int threads_ = 0;
	int allowed_;
	bool closing_ = false;
	HANDLE *events_ = nullptr;
	unsigned int event_count_ = 0;
};

Engine *current_engine();
// Leaves the scheduler the thread attached itself to last; false when it attached itself to none.
bool detach();
unsigned int processor_count();
void run_chore_job(Job &job);
int next_object_id();
unsigned long highest_bit(size_t value);

// Around a wait of a thread that may be one of a scheduler's.
class WaitScope {
public:
	explicit WaitScope(ThreadContext &context) : engine_(context.worker_of)
	{
		if (engine_)
			engine_->begin_wait();
	}
	~WaitScope()
	{
		if (engine_)
			engine_->end_wait();
	}
	WaitScope(const WaitScope &) = delete;

private:
	Engine *engine_;
};

class Guard {
public:
	explicit Guard(SRWLOCK &lock) : lock_(lock) { AcquireSRWLockExclusive(&lock_); }
	~Guard() { ReleaseSRWLockExclusive(&lock_); }
	Guard(const Guard &) = delete;

private:
	SRWLOCK &lock_;
};

}
