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

void wait_for_tasks(Collection *collection)
{
	Engine *engine = current_engine();
	while (Job *job = engine->take(collection)) {
		raven::run_chore_job(*job);
		delete job;
	}
	ThreadContext *context = current_context();
	Waiter waiter{context, nullptr, 0};
	{
		Guard hold(lock_of(collection));
		if (!collection->pending)
			return;
		waiter.next = collection->waiting == not_waited ? nullptr : collection->waiters;
		collection->waiters = &waiter;
		collection->waiting = 0;
	}
	context->wait(waiter, INFINITE);
}

Concurrency::details::_TaskCollectionStatus run_and_wait(Collection *collection, Concurrency::details::_UnrealizedChore *program_chore)
{
	if (Chore *chore = reinterpret_cast<Chore *>(program_chore)) {
		if (chore->collection)
			throw Concurrency::invalid_multiple_scheduling();
		const bool owned = chore->runtime_owns;
		run_body(collection, chore);
		if (owned)
			delete reinterpret_cast<Deletable *>(chore);
	}
	wait_for_tasks(collection);
	const bool was_cancelled = (outcome_of(collection) & cancelled) != 0 || token_cancelled(collection);
	void *outcome = InterlockedExchangePointer(&collection->outcome, nullptr);
	if (auto *kept = reinterpret_cast<std::exception_ptr *>(reinterpret_cast<ULONG_PTR>(outcome) & ~flags)) {
		const std::exception_ptr exception = *kept;
		delete kept;
		std::rethrow_exception(exception);
	}
	return was_cancelled ? Concurrency::details::_Canceled : Concurrency::details::_Completed;
}

// A task whose own group was cancelled leaves by an exception that the runtime takes back.
void leave_when_cancelled()
{
	const ThreadContext *context = known_context();
	if (context && context->collection && is_cancelled(context->collection))
		throw Concurrency::details::_Interruption_exception();
}

void drop_outcome(Collection *collection)
{
	delete reinterpret_cast<std::exception_ptr *>(outcome_of(collection) & ~flags);
	collection->outcome = nullptr;
}

void __cdecl cancel_by_token(void *data)
{
	cancel(static_cast<Collection *>(data));
}

}

void raven::run_chore_job(Job &job)
{
	run_wrapped(static_cast<Concurrency::details::_UnrealizedChore *>(job.data));
}

namespace Concurrency {

bool Context::IsCurrentTaskCollectionCanceling()
{
	const ThreadContext *context = known_context();
	return context && context->collection && is_cancelled(context->collection);
}

bool is_current_task_group_canceling()
{
	return Context::IsCurrentTaskCollectionCanceling();
}

namespace details {

// The program is about to destroy a task that may still have to run. While an exception leaves its function, what the task waits for may
// come from an object destroyed only later, so the group itself waits at its own end; otherwise the group ends here.
void _UnrealizedChore::_CheckTaskCollection()
{
	Collection *collection = reinterpret_cast<const Chore *>(this)->collection;
	if (!collection)
		return;
	cancel(collection);
	if (std::uncaught_exceptions())
		return;
	wait_for_tasks(collection);
	throw missing_wait();
}

_StructuredTaskCollection::_StructuredTaskCollection(_CancellationTokenState *token)
{
	Collection &own = *reinterpret_cast<Collection *>(this);
	own = Collection{nullptr, -1, nullptr, nullptr, 0, not_waited, nullptr, nullptr};
	if (token && token != _CancellationTokenState::_None()) {
		token->_Reference();
		own.token = token;
		take_ownership(&own);
		_M_pTokenState = token;
	}
}

_StructuredTaskCollection::~_StructuredTaskCollection()
{
	Collection &own = *reinterpret_cast<Collection *>(this);
	const bool missing = own.pending != 0;
	if (missing) {
		_Cancel();
		wait_for_tasks(&own);
	}
	_CleanupToken();
	drop_outcome(&own);
	if (missing && !std::uncaught_exceptions())
		throw missing_wait();
}

void _StructuredTaskCollection::_CleanupToken()
{
	Collection &own = *reinterpret_cast<Collection *>(this);
	if (auto *token = static_cast<_CancellationTokenState *>(own.token)) {
		own.token = nullptr;
		if (token != _CancellationTokenState::_None())
			token->_Release();
	}
}

void _StructuredTaskCollection::_Schedule(_UnrealizedChore *chore)
{
	schedule(reinterpret_cast<Collection *>(this), chore);
}

void _StructuredTaskCollection::_Schedule(_UnrealizedChore *chore, location *)
{
	schedule(reinterpret_cast<Collection *>(this), chore);
}

_TaskCollectionStatus __stdcall _StructuredTaskCollection::_RunAndWait(_UnrealizedChore *chore)
{
	Collection *own = reinterpret_cast<Collection *>(this);
	take_ownership(own);
	const _TaskCollectionStatus status = run_and_wait(own, chore);
	leave_when_cancelled();
	return status;
}

void _StructuredTaskCollection::_Abort()
{
	Collection *own = reinterpret_cast<Collection *>(this);
	cancel(own);
	wait_for_tasks(own);
	drop_outcome(own);
}

void _StructuredTaskCollection::_Cancel()
{
	Collection *own = reinterpret_cast<Collection *>(this);
	take_ownership(own);
	cancel(own);
}

bool _StructuredTaskCollection::_IsCanceling()
{
	return is_cancelled(reinterpret_cast<Collection *>(this));
}

// A group of this kind may live longer than the task that made it, so it belongs to a surrounding group only while a task waits for it.
_TaskCollection::_TaskCollection() : _TaskCollection(nullptr) {}

_TaskCollection::_TaskCollection(_CancellationTokenState *token)
{
	memset(this, 0, sizeof(*this));
	Collection &own = *reinterpret_cast<Collection *>(this);
	own.depth = -1;
	own.owner = this;
	own.waiting = not_waited;
	if (token && token != _CancellationTokenState::_None()) {
		token->_Reference();
		own.token = token;
		_M_pNextAlias = reinterpret_cast<_TaskCollection *>(token->_RegisterCallback(cancel_by_token, &own));
	}
}

_TaskCollection::~_TaskCollection()
{
	Collection &own = *reinterpret_cast<Collection *>(this);
	const bool missing = own.pending != 0;
	if (missing) {
		cancel(&own);
		wait_for_tasks(&own);
	}
	if (auto *token = static_cast<_CancellationTokenState *>(own.token)) {
		auto *registration = reinterpret_cast<_CancellationTokenRegistration *>(_M_pNextAlias);
		token->_DeregisterCallback(registration);
		registration->_Release();
		token->_Release();
	}
	drop_outcome(&own);
	if (missing && !std::uncaught_exceptions())
		throw missing_wait();
}

void _TaskCollection::_Schedule(_UnrealizedChore *chore)
{
	schedule(reinterpret_cast<Collection *>(this), chore);
}

void _TaskCollection::_Schedule(_UnrealizedChore *chore, location *)
{
	schedule(reinterpret_cast<Collection *>(this), chore);
}

_TaskCollectionStatus __stdcall _TaskCollection::_RunAndWait(_UnrealizedChore *chore)
{
	Collection *own = reinterpret_cast<Collection *>(this);
	Collection *outer = current_context()->collection;
	// Another thread may wait for it too, or this very group may be the one whose task runs here.
	const bool adopted = outer && !is_within(outer, own) && !InterlockedCompareExchangePointer(reinterpret_cast<void *volatile *>(&own->parent), outer, nullptr);
	if (adopted && is_cancelled(outer))
		signal_beacons(own);
	_TaskCollectionStatus status;
	try {
		status = run_and_wait(own, chore);
	} catch (...) {
		if (adopted)
			own->parent = nullptr;
		throw;
	}
	if (adopted)
		own->parent = nullptr;
	leave_when_cancelled();
	return status;
}

void _TaskCollection::_Cancel()
{
	cancel(reinterpret_cast<Collection *>(this));
}

bool _TaskCollection::_IsCanceling()
{
	return is_cancelled(reinterpret_cast<Collection *>(this));
}

_AsyncTaskCollection::_AsyncTaskCollection(_CancellationTokenState *token) : _M_taskCollection(token) {}

_AsyncTaskCollection *_AsyncTaskCollection::_NewCollection(_CancellationTokenState *token)
{
	return new _AsyncTaskCollection(token);
}

void _AsyncTaskCollection::_Destroy()
{
	delete this;
}

_Cancellation_beacon::_Cancellation_beacon()
{
	const ThreadContext *context = known_context();
	auto *beacon = new Beacon{0, context ? context->collection : nullptr, nullptr, nullptr};
	{
		Guard hold(beacon_lock);
		beacon->next = beacons;
		if (beacons)
			beacons->previous = beacon;
		beacons = beacon;
	}
	if (beacon->collection && is_cancelled(beacon->collection))
		InterlockedIncrement(&beacon->signals);
	_M_pRef = reinterpret_cast<_Beacon_reference *>(beacon);
}

_Cancellation_beacon::~_Cancellation_beacon()
{
	Beacon *beacon = reinterpret_cast<Beacon *>(_M_pRef);
	{
		Guard hold(beacon_lock);
		(beacon->previous ? beacon->previous->next : beacons) = beacon->next;
		if (beacon->next)
			beacon->next->previous = beacon->previous;
	}
	delete beacon;
}

bool _Cancellation_beacon::_Confirm_cancel()
{
	Beacon *beacon = reinterpret_cast<Beacon *>(_M_pRef);
	if (beacon->collection && is_cancelled(beacon->collection))
		return true;
	InterlockedDecrement(&beacon->signals);
	return false;
}

}

}
