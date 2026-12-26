// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// Agents, timers and memory.

#include "engine.h"

#include <agents.h>

#include <memory>
#include <vector>

using raven::current_context;

namespace {

constexpr size_t cache_line = 128;

}

namespace Concurrency {

// The memory of short-lived objects. The process heap already keeps freed blocks of a size at hand for each processor.
void *Alloc(size_t size)
{
	void *memory = HeapAlloc(GetProcessHeap(), 0, size ? size : 1);
	if (!memory)
		throw std::bad_alloc();
	return memory;
}

void Free(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

void wait(unsigned int milliseconds)
{
	if (!milliseconds) {
		Context::Yield();
		return;
	}
	raven::ThreadContext *context = current_context();
	raven::Waiter never{context, nullptr, 0};
	context->wait(never, milliseconds);
}

agent::agent() : _M_fStartable(TRUE), _M_fCancelable(TRUE), _M_pScheduler(nullptr), _M_pScheduleGroup(nullptr)
{
	send(_M_status, agent_created);
}

agent::agent(Scheduler &scheduler) : _M_fStartable(TRUE), _M_fCancelable(TRUE), _M_pScheduler(&scheduler), _M_pScheduleGroup(nullptr)
{
	send(_M_status, agent_created);
}

agent::agent(ScheduleGroup &group) : _M_fStartable(TRUE), _M_fCancelable(TRUE), _M_pScheduler(nullptr), _M_pScheduleGroup(&group)
{
	send(_M_status, agent_created);
}

agent::~agent() {}

ISource<agent_status> *agent::status_port()
{
	return &_M_status;
}

agent_status agent::status()
{
	return _M_status.has_value() ? _M_status.value() : agent_created;
}

// Only the thread that takes the right to cancel away may run the agent.
void agent::_Agent_task_wrapper(void *data)
{
	agent *self = static_cast<agent *>(data);
	if (!InterlockedCompareExchange(&self->_M_fCancelable, FALSE, TRUE))
		return;
	send(self->_M_status, agent_started);
	self->run();
}
