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
