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
