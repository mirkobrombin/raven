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

bool agent::start()
{
	if (!InterlockedCompareExchange(&_M_fStartable, FALSE, TRUE))
		return false;
	send(_M_status, agent_runnable);
	const TaskProc run = &agent::_Agent_task_wrapper;
	if (_M_pScheduleGroup)
		_M_pScheduleGroup->ScheduleTask(run, this);
	else if (_M_pScheduler)
		_M_pScheduler->ScheduleTask(run, this);
	else
		CurrentScheduler::ScheduleTask(run, this);
	return true;
}

bool agent::cancel()
{
	InterlockedExchange(&_M_fStartable, FALSE);
	if (!InterlockedCompareExchange(&_M_fCancelable, FALSE, TRUE))
		return false;
	send(_M_status, agent_canceled);
	return true;
}

bool agent::done()
{
	InterlockedExchange(&_M_fStartable, FALSE);
	InterlockedExchange(&_M_fCancelable, FALSE);
	const agent_status now = status();
	if (now == agent_canceled || now == agent_done)
		return false;
	send(_M_status, agent_done);
	return true;
}

namespace {

bool is_final(const agent_status &status)
{
	return status == agent_canceled || status == agent_done;
}

}

agent_status agent::wait(agent *waited, unsigned int milliseconds)
{
	if (!waited)
		throw std::invalid_argument("_PAgent");
	return receive<agent_status>(waited->status_port(), is_final, milliseconds);
}

void agent::wait_for_all(size_t count, agent **agents, agent_status *statuses, unsigned int milliseconds)
{
	if (!agents)
		throw std::invalid_argument("_PAgents");
	const ULONGLONG start = GetTickCount64();
	for (size_t each = 0; each < count; ++each) {
		unsigned int left = milliseconds;
		if (milliseconds != COOPERATIVE_TIMEOUT_INFINITE) {
			const ULONGLONG gone = GetTickCount64() - start;
			left = gone < milliseconds ? static_cast<unsigned int>(milliseconds - gone) : 0;
		}
		const agent_status status = wait(agents[each], left);
		if (statuses)
			statuses[each] = status;
	}
}

void agent::wait_for_one(size_t count, agent **agents, agent_status &status, size_t &index, unsigned int milliseconds)
{
	if (!agents)
		throw std::invalid_argument("_PAgents");
	for (size_t each = 0; each < count; ++each)
		if (!agents[each])
			throw std::invalid_argument("_PAgents");
	// Each agent's status is passed on to one place, with the agent's number.
	struct Found {
		size_t index;
		agent_status status;
	};
	single_assignment<Found> first;
	std::vector<std::unique_ptr<transformer<agent_status, Found>>> numbers;
	for (size_t each = 0; each < count; ++each) {
		numbers.push_back(std::make_unique<transformer<agent_status, Found>>([each](const agent_status &now) { return Found{each, now}; }, &first,
			is_final));
		agents[each]->_M_status.link_target(numbers.back().get());
	}
	const Found found = receive(first, milliseconds);
	status = found.status;
	index = found.index;
}

namespace details {
