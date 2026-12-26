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
