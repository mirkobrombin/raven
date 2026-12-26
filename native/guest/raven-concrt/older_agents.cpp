// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// Agents of programs built before 2015. Theirs are smaller than those of the later headers, so what msvcp100.dll, msvcp110.dll and msvcp120.dll
// put in a program's object is the address of one of these.

#include "engine.h"

#include <agents.h>

#include <memory>
#include <new>
#include <utility>
#include <vector>

using namespace Concurrency;

#define OLDER extern "C" __declspec(dllexport)

namespace {

// What a program built with Visual C++ 2010 links to an agent: its functions stand as here, one fewer than in later headers.
class OlderBlock {
public:
	virtual ~OlderBlock() = default;
	virtual message_status propagate(message<agent_status> *, ISource<agent_status> *) = 0;
	virtual message_status send(message<agent_status> *, ISource<agent_status> *) = 0;
	virtual void link_source(ISource<agent_status> *) = 0;
	virtual void unlink_source(ISource<agent_status> *) = 0;
	virtual void unlink_sources() = 0;
};

// Such a block as the source of today sees it.
class LinkedBlock : public ITarget<agent_status> {
public:
	LinkedBlock(ITarget<agent_status> *block, ISource<agent_status> *port, LinkedBlock *next)
		: block(block), next(next), older(reinterpret_cast<OlderBlock *>(block)), port(port) {}
	message_status propagate(message<agent_status> *told, ISource<agent_status> *) override
	{
		return older->propagate(told, port);
	}
	message_status send(message<agent_status> *told, ISource<agent_status> *) override
	{
		return older->send(told, port);
	}
	bool supports_anonymous_source() override
	{
		return true;
	}

	ITarget<agent_status> *const block;
	LinkedBlock *const next;

protected:
	void link_source(ISource<agent_status> *) override
	{
		older->link_source(port);
	}
	void unlink_source(ISource<agent_status> *) override
	{
		older->unlink_source(port);
	}
	void unlink_sources() override
	{
		older->unlink_sources();
	}

private:
	OlderBlock *const older;
	ISource<agent_status> *const port;
};

// An agent's status as those blocks see it.
class StatusPort : public ISource<agent_status> {
public:
	explicit StatusPort(ISource<agent_status> *source) : source(source) {}
	~StatusPort()
	{
		while (blocks)
			delete std::exchange(blocks, blocks->next);
	}
	void link_target(ITarget<agent_status> *block) override
	{
		source->link_target(seen(block));
	}
	void unlink_target(ITarget<agent_status> *block) override
	{
		source->unlink_target(seen(block));
	}
	void unlink_targets() override
	{
		source->unlink_targets();
	}
	message<agent_status> *accept(runtime_object_identity id, ITarget<agent_status> *block) override
	{
		return source->accept(id, seen(block));
	}
	bool reserve(runtime_object_identity id, ITarget<agent_status> *block) override
	{
		return source->reserve(id, seen(block));
	}
	message<agent_status> *consume(runtime_object_identity id, ITarget<agent_status> *block) override
	{
		return source->consume(id, seen(block));
	}
	void release(runtime_object_identity id, ITarget<agent_status> *block) override
	{
		source->release(id, seen(block));
	}
	void acquire_ref(ITarget<agent_status> *block) override
	{
		source->acquire_ref(seen(block));
	}
	void release_ref(ITarget<agent_status> *block) override
	{
		source->release_ref(seen(block));
	}

private:
	// A block may take a message after it was unlinked, so what stands for it stays as long as the agent does.
	ITarget<agent_status> *seen(ITarget<agent_status> *block)
	{
		if (!block)
			return nullptr;
		AcquireSRWLockExclusive(&lock);
		LinkedBlock *found = blocks;
		while (found && found->block != block)
			found = found->next;
		if (!found)
			found = blocks = new (std::nothrow) LinkedBlock(block, this, blocks);
		ReleaseSRWLockExclusive(&lock);
		if (!found)
			throw std::bad_alloc();
		return found;
	}

	ISource<agent_status> *const source;
	LinkedBlock *blocks = nullptr;
	SRWLOCK lock = SRWLOCK_INIT;
};

}

struct raven_agent {
	StatusPort older_port{&status};
	overwrite_buffer<agent_status> status;
	volatile LONG startable = TRUE, cancelable = TRUE;
	Scheduler *scheduler;
	ScheduleGroup *group;
	void(__cdecl *run)(void *);
	void *object;
};

namespace {

agent_status status_of(raven_agent *agent)
{
	return agent->status.has_value() ? agent->status.value() : agent_created;
}

bool is_final(const agent_status &status)
{
	return status == agent_canceled || status == agent_done;
}

// Only the thread that takes the right to cancel away may run the agent.
void __cdecl run_agent(void *data)
{
	raven_agent *const agent = static_cast<raven_agent *>(data);
	if (!InterlockedCompareExchange(&agent->cancelable, FALSE, TRUE))
		return;
	send(agent->status, agent_started);
	agent->run(agent->object);
}

}

OLDER raven_agent *__cdecl raven_agent_make(Scheduler *scheduler, ScheduleGroup *group, void(__cdecl *run)(void *), void *object)
{
	raven_agent *const agent = new raven_agent;
	agent->scheduler = scheduler;
	agent->group = group;
	agent->run = run;
	agent->object = object;
	send(agent->status, agent_created);
	return agent;
}

OLDER void __cdecl raven_agent_destroy(raven_agent *agent)
{
	delete agent;
}

OLDER ISource<agent_status> *__cdecl raven_agent_status_port(raven_agent *agent)
{
	return &agent->status;
}

// What an agent's status is to the blocks of 2010.
OLDER ISource<agent_status> *__cdecl raven_agent_older_port(raven_agent *agent)
{
	return &agent->older_port;
}

OLDER agent_status __cdecl raven_agent_status(raven_agent *agent)
{
	return status_of(agent);
}

OLDER bool __cdecl raven_agent_start(raven_agent *agent)
{
	if (!InterlockedCompareExchange(&agent->startable, FALSE, TRUE))
		return false;
	send(agent->status, agent_runnable);
	if (agent->group)
		agent->group->ScheduleTask(run_agent, agent);
	else if (agent->scheduler)
		agent->scheduler->ScheduleTask(run_agent, agent);
	else
		CurrentScheduler::ScheduleTask(run_agent, agent);
	return true;
}

OLDER bool __cdecl raven_agent_cancel(raven_agent *agent)
{
	InterlockedExchange(&agent->startable, FALSE);
	if (!InterlockedCompareExchange(&agent->cancelable, FALSE, TRUE))
		return false;
	send(agent->status, agent_canceled);
	return true;
}

OLDER bool __cdecl raven_agent_done(raven_agent *agent)
{
	InterlockedExchange(&agent->startable, FALSE);
	InterlockedExchange(&agent->cancelable, FALSE);
	if (is_final(status_of(agent)))
		return false;
	send(agent->status, agent_done);
	return true;
}

OLDER agent_status __cdecl raven_agent_wait(raven_agent *agent, unsigned int milliseconds)
{
	return receive<agent_status>(agent->status, is_final, milliseconds);
}

OLDER void __cdecl raven_agent_wait_for_one(size_t count, raven_agent **agents, agent_status *status, size_t *index, unsigned int milliseconds)
{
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
		agents[each]->status.link_target(numbers.back().get());
	}
	const Found found = receive(first, milliseconds);
	*status = found.status;
	*index = found.index;
}
