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
