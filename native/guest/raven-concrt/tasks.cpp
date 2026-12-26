// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// Groups of tasks. The thread that waits for a group runs what no other thread has begun; a cancelled group's tasks are only counted.

#include "engine.h"

#include <ppl.h>

using raven::Collection;
using raven::Engine;
using raven::Guard;
using raven::Job;
using raven::ThreadContext;
using raven::Waiter;
using raven::current_context;
using raven::current_engine;
using raven::known_context;

namespace {

constexpr LONG not_waited = static_cast<LONG>(0x80000000);
constexpr ULONG_PTR cancelled = 2;
constexpr ULONG_PTR flags = 7;

struct Chore {
	void *functions;
	void(__cdecl *function)(void *);
	Collection *collection;
	void(__cdecl *wrapper)(Concurrency::details::_UnrealizedChore *);
	bool runtime_owns;
	bool detached;
};
static_assert(sizeof(Chore) == sizeof(Concurrency::details::_UnrealizedChore));

// The first function of a chore is its destructor, which gives the memory back the way the program took it.
struct Deletable {
	virtual ~Deletable() = 0;
};

struct Beacon {
	volatile long signals;
	Collection *collection;
	Beacon *previous;
	Beacon *next;
};

SRWLOCK beacon_lock = SRWLOCK_INIT;
Beacon *beacons;

// A group may be gone as soon as its last task is counted, so its lock cannot be inside it.
SRWLOCK &lock_of(const Collection *collection)
{
	static SRWLOCK locks[64];
	const ULONG_PTR address = reinterpret_cast<ULONG_PTR>(collection);
	return locks[(address >> 4 ^ address >> 10) % 64];
}

ULONG_PTR outcome_of(const Collection *collection)
{
	return reinterpret_cast<ULONG_PTR>(collection->outcome);
}

bool token_cancelled(const Collection *collection)
{
	const auto *token = static_cast<Concurrency::details::_CancellationTokenState *>(collection->token);
	return token && token != Concurrency::details::_CancellationTokenState::_None() && token->_IsCanceled();
}

// Its other values are only there once a thread has used it.
bool is_cancelled(const Collection *collection)
{
	for (; collection; collection = collection->owner ? collection->parent : nullptr)
		if (outcome_of(collection) & cancelled || token_cancelled(collection))
			return true;
	return false;
}

bool is_within(const Collection *collection, const Collection *outer)
{
	for (; collection; collection = collection->owner ? collection->parent : nullptr)
		if (collection == outer)
			return true;
	return false;
}

void signal_beacons(const Collection *collection)
{
	Guard hold(beacon_lock);
	for (Beacon *beacon = beacons; beacon; beacon = beacon->next)
		if (is_within(beacon->collection, collection))
			InterlockedIncrement(&beacon->signals);
}

void cancel(Collection *collection)
{
	for (;;) {
		void *now = collection->outcome;
		if (reinterpret_cast<ULONG_PTR>(now) & cancelled)
			return;
		void *next = reinterpret_cast<void *>(reinterpret_cast<ULONG_PTR>(now) | cancelled);
		if (InterlockedCompareExchangePointer(&collection->outcome, next, now) == now)
			break;
	}
	signal_beacons(collection);
}

// The first exception of a group is the one its waiter gets.
void keep_exception(Collection *collection)
{
	auto *kept = new std::exception_ptr(std::current_exception());
	for (;;) {
		void *now = collection->outcome;
		if (reinterpret_cast<ULONG_PTR>(now) & ~flags) {
			delete kept;
			break;
		}
		void *next = reinterpret_cast<void *>(reinterpret_cast<ULONG_PTR>(now) | reinterpret_cast<ULONG_PTR>(kept));
		if (InterlockedCompareExchangePointer(&collection->outcome, next, now) == now)
			break;
	}
	cancel(collection);
}

void run_body(Collection *collection, Chore *chore)
{
	ThreadContext *context = current_context();
	Collection *before = context->collection;
	context->collection = collection;
	try {
		if (!is_cancelled(collection))
			chore->function(chore);
	} catch (const Concurrency::details::_Interruption_exception &) {
	} catch (...) {
		keep_exception(collection);
	}
	context->collection = before;
}

void count_one(Collection *collection)
{
	Guard hold(lock_of(collection));
	if (InterlockedDecrement(&collection->pending) || collection->waiting == not_waited)
		return;
	Waiter *waiter = collection->waiters;
	collection->waiters = nullptr;
	while (waiter) {
		Waiter *next = waiter->next;
		ThreadContext::tell(*waiter);
		waiter = next;
	}
}

void take_ownership(Collection *collection)
{
	if (collection->owner)
		return;
	ThreadContext *context = current_context();
	collection->parent = context->collection;
	collection->owner = context;
}

void __cdecl run_wrapped(Concurrency::details::_UnrealizedChore *program_chore)
{
	Chore *chore = reinterpret_cast<Chore *>(program_chore);
	Collection *collection = chore->collection;
	const bool owned = chore->runtime_owns;
	run_body(collection, chore);
	chore->collection = nullptr;
	if (owned)
		delete reinterpret_cast<Deletable *>(chore);
	count_one(collection);
}

void schedule(Collection *collection, Concurrency::details::_UnrealizedChore *program_chore)
{
	Chore *chore = reinterpret_cast<Chore *>(program_chore);
	if (chore->collection)
		throw Concurrency::invalid_multiple_scheduling();
	take_ownership(collection);
	chore->collection = collection;
	chore->wrapper = run_wrapped;
	InterlockedIncrement(&collection->pending);
	try {
		current_engine()->submit(nullptr, chore, collection, current_context()->group);
	} catch (...) {
		chore->collection = nullptr;
		InterlockedDecrement(&collection->pending);
		throw;
	}
}
