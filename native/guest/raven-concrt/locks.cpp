// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// The locks of the Concurrency Runtime. All of them hand themselves to the thread that has waited longest, and a thread of a scheduler that
// waits lets another one work.

#include "engine.h"

using raven::Guard;
using raven::ThreadContext;
using raven::Waiter;
using raven::current_context;

namespace {

struct Queue {
	Waiter *first;
	Waiter *last;

	void add(Waiter &waiter)
	{
		(last ? last->next : first) = &waiter;
		last = &waiter;
	}
	Waiter *take()
	{
		Waiter *waiter = first;
		if (waiter) {
			first = waiter->next;
			if (!first)
				last = nullptr;
		}
		return waiter;
	}
	bool remove(Waiter &waiter)
	{
		Waiter *before = nullptr;
		for (Waiter *each = first; each; before = each, each = each->next)
			if (each == &waiter) {
				(before ? before->next : first) = waiter.next;
				if (last == &waiter)
					last = before;
				return true;
			}
		return false;
	}
};

// What the objects that programs hold are used for here; zero is a free lock.
struct Exclusive {
	SRWLOCK guard;
	ThreadContext *owner;
	Queue queue;

	bool lock(DWORD milliseconds)
	{
		ThreadContext *context = current_context();
		Waiter waiter{context, nullptr, 0};
		{
			Guard hold(guard);
			if (!owner) {
				owner = context;
				return true;
			}
			if (owner == context)
				return false;
			queue.add(waiter);
		}
		if (context->wait(waiter, milliseconds))
			return true;
		// The lock may have come just after the time was over.
		Guard hold(guard);
		return !queue.remove(waiter);
	}
	bool try_lock()
	{
		ThreadContext *context = current_context();
		Guard hold(guard);
		if (owner)
			return false;
		owner = context;
		return true;
	}
	void unlock()
	{
		Guard hold(guard);
		Waiter *next = queue.take();
		owner = next ? next->context : nullptr;
		if (next)
			ThreadContext::tell(*next);
	}
};

// Writers go before readers that come after them.
struct Shared {
	SRWLOCK guard;
	ThreadContext *writer;
	Queue writers;
	Waiter *readers;
	LONG reading;

	void let_in()
	{
		if (writer || reading)
			return;
		if (Waiter *next = writers.take()) {
			writer = next->context;
			ThreadContext::tell(*next);
			return;
		}
		while (Waiter *reader = readers) {
			readers = reader->next;
			++reading;
			ThreadContext::tell(*reader);
		}
	}
};

struct Signal {
	Waiter *waiters;
	void *is_set;
	SRWLOCK guard;
};

template <class Kept, class Object>
Kept &as(Object *object)
{
	static_assert(sizeof(Kept) <= sizeof(Object));
	return *reinterpret_cast<Kept *>(object);
}

// An event's waiter that stands in the queues of several events at once.
struct EventWaiter : Waiter {
	Signal *signal;
	struct EventWait *wait;
	size_t index;
};

struct EventWait {
	Waiter done;
	SRWLOCK guard;
	size_t missing;
	size_t which;
};

// The event's lock is held.
void tell_event(EventWaiter &waiter)
{
	EventWait &wait = *waiter.wait;
	Guard hold(wait.guard);
	waiter.ready = 1;
	if (wait.missing && !--wait.missing) {
		wait.which = waiter.index;
		ThreadContext::tell(wait.done);
	}
}

}

namespace Concurrency {

namespace details {

// The C++ library waits with this one, and only it knows the declaration.
class _CONCRTIMP _Condition_variable {
public:
	_Condition_variable();
	~_Condition_variable();
	void wait(critical_section &section);
	bool wait_for(critical_section &section, unsigned int milliseconds);
	void notify_one();
	void notify_all();
	_Condition_variable(const _Condition_variable &) = delete;
	_Condition_variable &operator=(const _Condition_variable &) = delete;

private:
	Waiter *first_;
	critical_section lock_;
};

}

critical_section::critical_section()
{
	memset(this, 0, sizeof(*this));
}

critical_section::~critical_section() {}

void critical_section::lock()
{
	if (!as<Exclusive>(this).lock(INFINITE))
		throw improper_lock("Lock already taken");
}

bool critical_section::try_lock()
{
	return as<Exclusive>(this).try_lock();
}

bool critical_section::try_lock_for(unsigned int milliseconds)
{
	Exclusive &own = as<Exclusive>(this);
	if (own.owner == current_context())
		throw improper_lock("Lock already taken");
	return own.lock(milliseconds);
}

void critical_section::unlock()
{
	as<Exclusive>(this).unlock();
}

critical_section::native_handle_type critical_section::native_handle()
{
	return *this;
}

critical_section::scoped_lock::scoped_lock(critical_section &section) : _M_critical_section(section)
{
	section.lock();
}

critical_section::scoped_lock::~scoped_lock()
{
	_M_critical_section.unlock();
}

reader_writer_lock::reader_writer_lock()
{
	memset(this, 0, sizeof(*this));
}

reader_writer_lock::~reader_writer_lock() {}

void reader_writer_lock::lock()
{
	Shared &own = as<Shared>(this);
	ThreadContext *context = current_context();
	Waiter waiter{context, nullptr, 0};
	{
		Guard hold(own.guard);
		if (own.writer == context)
			throw improper_lock("Lock already taken");
		if (!own.writer && !own.reading) {
			own.writer = context;
			return;
		}
		own.writers.add(waiter);
	}
	context->wait(waiter, INFINITE);
}

bool reader_writer_lock::try_lock()
{
	Shared &own = as<Shared>(this);
	ThreadContext *context = current_context();
	Guard hold(own.guard);
	if (own.writer || own.reading)
		return false;
	own.writer = context;
	return true;
}

void reader_writer_lock::lock_read()
{
	Shared &own = as<Shared>(this);
	ThreadContext *context = current_context();
	Waiter waiter{context, nullptr, 0};
	{
		Guard hold(own.guard);
		if (own.writer == context)
			throw improper_lock("Lock already taken as a writer");
		if (!own.writer && !own.writers.first) {
			++own.reading;
			return;
		}
		waiter.next = own.readers;
		own.readers = &waiter;
	}
	context->wait(waiter, INFINITE);
}

bool reader_writer_lock::try_lock_read()
{
	Shared &own = as<Shared>(this);
	Guard hold(own.guard);
	if (own.writer || own.writers.first)
		return false;
	++own.reading;
	return true;
}

void reader_writer_lock::unlock()
{
	Shared &own = as<Shared>(this);
	Guard hold(own.guard);
	if (own.reading) {
		--own.reading;
		own.let_in();
		return;
	}
	own.writer = nullptr;
	// The readers that came while the writer had the lock go before the next writer, so that neither side waits for ever.
	if (own.readers)
		while (Waiter *reader = own.readers) {
			own.readers = reader->next;
			++own.reading;
			ThreadContext::tell(*reader);
		}
	else
		own.let_in();
}

reader_writer_lock::scoped_lock::scoped_lock(reader_writer_lock &lock) : _M_reader_writer_lock(lock)
{
	lock.lock();
}

reader_writer_lock::scoped_lock::~scoped_lock()
{
	_M_reader_writer_lock.unlock();
}

reader_writer_lock::scoped_lock_read::scoped_lock_read(reader_writer_lock &lock) : _M_reader_writer_lock(lock)
{
	lock.lock_read();
}

reader_writer_lock::scoped_lock_read::~scoped_lock_read()
{
	_M_reader_writer_lock.unlock();
}

event::event()
{
	memset(this, 0, sizeof(*this));
}

event::~event() {}

void event::set()
{
	Signal &own = as<Signal>(this);
	Guard hold(own.guard);
	own.is_set = &own;
	Waiter *each = own.waiters;
	own.waiters = nullptr;
	while (each) {
		Waiter *next = each->next;
		tell_event(static_cast<EventWaiter &>(*each));
		each = next;
	}
}

void event::reset()
{
	Signal &own = as<Signal>(this);
	Guard hold(own.guard);
	own.is_set = nullptr;
}

size_t event::wait(unsigned int milliseconds)
{
	event *self = this;
	return wait_for_multiple(&self, 1, true, milliseconds);
}

size_t event::wait_for_multiple(event **events, size_t count, bool all, unsigned int milliseconds)
{
	if (!events)
		throw std::invalid_argument("pEvents");
	if (!count)
		return 0;
	for (size_t index = 0; index < count; ++index)
		if (!events[index])
			throw std::invalid_argument("pEvents");
	ThreadContext *context = current_context();
	EventWaiter one;
	EventWaiter *waiters = count == 1 ? &one : new EventWaiter[count];
	EventWait wait{{context, nullptr, 0}, SRWLOCK_INIT, all ? count : 1, COOPERATIVE_WAIT_TIMEOUT};
	for (size_t index = 0; index < count; ++index) {
		Signal &signal = as<Signal>(events[index]);
		EventWaiter &waiter = waiters[index];
		waiter.context = context;
		waiter.ready = 0;
		waiter.signal = &signal;
		waiter.wait = &wait;
		waiter.index = index;
		Guard hold(signal.guard);
		if (signal.is_set) {
			tell_event(waiter);
		} else {
			waiter.next = signal.waiters;
			signal.waiters = &waiter;
		}
	}
	const bool done = context->wait(wait.done, milliseconds);
	// Whoever tells a waiter holds its event's lock, so none is used any more once it was looked for under that lock.
	for (size_t index = 0; index < count; ++index) {
		Signal &signal = *waiters[index].signal;
		Guard hold(signal.guard);
		for (Waiter **link = &signal.waiters; *link; link = &(*link)->next)
			if (*link == &waiters[index]) {
				*link = waiters[index].next;
				break;
			}
	}
	if (waiters != &one)
		delete[] waiters;
	if (!done && !wait.done.ready)
		return COOPERATIVE_WAIT_TIMEOUT;
	return wait.which;
}

namespace details {

_NonReentrantBlockingLock::_NonReentrantBlockingLock()
{
	static_assert(sizeof(_M_criticalSection) >= sizeof(CRITICAL_SECTION));
	InitializeCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(_M_criticalSection));
}

_NonReentrantBlockingLock::~_NonReentrantBlockingLock()
{
	DeleteCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(_M_criticalSection));
}

void _NonReentrantBlockingLock::_Acquire()
{
	EnterCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(_M_criticalSection));
}

bool _NonReentrantBlockingLock::_TryAcquire()
{
	return TryEnterCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(_M_criticalSection)) != 0;
}

void _NonReentrantBlockingLock::_Release()
{
	LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(_M_criticalSection));
}

_ReentrantBlockingLock::_ReentrantBlockingLock()
{
	InitializeCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(_M_criticalSection));
}

_ReentrantBlockingLock::~_ReentrantBlockingLock()
{
	DeleteCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(_M_criticalSection));
}

void _ReentrantBlockingLock::_Acquire()
{
	EnterCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(_M_criticalSection));
}

bool _ReentrantBlockingLock::_TryAcquire()
{
	return TryEnterCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(_M_criticalSection)) != 0;
}

void _ReentrantBlockingLock::_Release()
{
	LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(_M_criticalSection));
}

unsigned int _SpinCount::_Value()
{
	static const unsigned int count = GetProcessorCount() > 1 ? 4000 : 0;
	return count;
}

void _UnderlyingYield()
{
	SwitchToThread();
}

template class _CONCRTIMP _SpinWait<0>;
template class _CONCRTIMP _SpinWait<1>;

namespace {

void wait_for_zero(volatile long &value, long wanted, long next)
{
	_SpinWaitBackoffNone spin(_UnderlyingYield);
	while (InterlockedCompareExchange(&value, next, wanted) != wanted)
		spin._SpinOnce();
}

}

_SpinLock::_SpinLock(volatile long &flag) : _M_flag(flag)
{
	wait_for_zero(_M_flag, 0, 1);
}

_SpinLock::~_SpinLock()
{
	InterlockedExchange(&_M_flag, 0);
}

_ReentrantLock::_ReentrantLock() : _M_recursionCount(0), _M_owner(-1) {}

void _ReentrantLock::_Acquire()
{
	const long self = static_cast<long>(GetCurrentThreadId());
	if (_M_owner != self)
		wait_for_zero(_M_owner, -1, self);
	++_M_recursionCount;
}

bool _ReentrantLock::_TryAcquire()
{
	const long self = static_cast<long>(GetCurrentThreadId());
	if (_M_owner != self && InterlockedCompareExchange(&_M_owner, self, -1) != -1)
		return false;
	++_M_recursionCount;
	return true;
}

void _ReentrantLock::_Release()
{
	if (_M_owner != static_cast<long>(GetCurrentThreadId()) || _M_recursionCount < 1)
		return;
	if (!--_M_recursionCount)
		InterlockedExchange(&_M_owner, -1);
}

// The state counts the readers, and is minus one while a writer has the lock.
_ReaderWriterLock::_ReaderWriterLock() : _M_state(_ReaderWriterLock::_Free), _M_numberOfWriters(0) {}

void _ReaderWriterLock::_AcquireRead()
{
	_SpinWaitBackoffNone spin(_UnderlyingYield);
	for (;;) {
		const long now = _M_state;
		if (now >= 0 && !_M_numberOfWriters && InterlockedCompareExchange(&_M_state, now + 1, now) == now)
			return;
		spin._SpinOnce();
	}
}

void _ReaderWriterLock::_ReleaseRead()
{
	InterlockedDecrement(&_M_state);
}

void _ReaderWriterLock::_AcquireWrite()
{
	InterlockedIncrement(&_M_numberOfWriters);
	wait_for_zero(_M_state, 0, -1);
	InterlockedDecrement(&_M_numberOfWriters);
}

void _ReaderWriterLock::_ReleaseWrite()
{
	InterlockedExchange(&_M_state, 0);
}

bool _ReaderWriterLock::_TryAcquireWrite()
{
	return InterlockedCompareExchange(&_M_state, -1, 0) == 0;
}

_NonReentrantPPLLock::_NonReentrantPPLLock() {}

void _NonReentrantPPLLock::_Acquire(void *)
{
	_M_criticalSection.lock();
}

void _NonReentrantPPLLock::_Release()
{
	_M_criticalSection.unlock();
}

_NonReentrantPPLLock::_Scoped_lock::_Scoped_lock(_NonReentrantPPLLock &lock) : _M_lock(lock)
{
	lock._Acquire(_M_lockNode);
}

_NonReentrantPPLLock::_Scoped_lock::~_Scoped_lock()
{
	_M_lock._Release();
}

_ReentrantPPLLock::_ReentrantPPLLock() : _M_recursionCount(0), _M_owner(-1) {}

void _ReentrantPPLLock::_Acquire(void *)
{
	const long self = static_cast<long>(GetCurrentThreadId());
	if (_M_owner != self) {
		_M_criticalSection.lock();
		_M_owner = self;
	}
	++_M_recursionCount;
}

void _ReentrantPPLLock::_Release()
{
	if (!--_M_recursionCount) {
		_M_owner = -1;
		_M_criticalSection.unlock();
	}
}

_ReentrantPPLLock::_Scoped_lock::_Scoped_lock(_ReentrantPPLLock &lock) : _M_lock(lock)
{
	lock._Acquire(_M_lockNode);
}

_ReentrantPPLLock::_Scoped_lock::~_Scoped_lock()
{
	_M_lock._Release();
}

// The condition keeps its waiters under the lock that is part of it.
_Condition_variable::_Condition_variable() : first_(nullptr) {}

_Condition_variable::~_Condition_variable() {}

void _Condition_variable::wait(critical_section &section)
{
	wait_for(section, COOPERATIVE_TIMEOUT_INFINITE);
}

bool _Condition_variable::wait_for(critical_section &section, unsigned int milliseconds)
{
	ThreadContext *context = current_context();
	Waiter waiter{context, nullptr, 0};
	{
		critical_section::scoped_lock hold(lock_);
		Waiter **link = &first_;
		while (*link)
			link = &(*link)->next;
		*link = &waiter;
	}
	section.unlock();
	bool told = context->wait(waiter, milliseconds);
	if (!told) {
		critical_section::scoped_lock hold(lock_);
		told = waiter.ready != 0;
		for (Waiter **link = &first_; *link; link = &(*link)->next)
			if (*link == &waiter) {
				*link = waiter.next;
				break;
			}
	}
	section.lock();
	return told;
}

void _Condition_variable::notify_one()
{
	critical_section::scoped_lock hold(lock_);
	if (Waiter *waiter = first_) {
		first_ = waiter->next;
		ThreadContext::tell(*waiter);
	}
}

void _Condition_variable::notify_all()
{
	critical_section::scoped_lock hold(lock_);
	Waiter *waiter = first_;
	first_ = nullptr;
	while (waiter) {
		Waiter *next = waiter->next;
		ThreadContext::tell(*waiter);
		waiter = next;
	}
}

}

}
