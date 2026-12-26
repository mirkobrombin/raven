// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// Agents, which later versions moved to concrt140.dll and made larger. A program's own class begins with one of these; the program knows its size
// and its two virtual functions, and asks these members for the rest. What an agent does is in raven-concrt/older_agents.cpp.

#include <Windows.h>

#include <stdexcept>
#include <vector>

struct raven_agent;

namespace Concurrency {

template <class Type>
class ISource;
class Scheduler;
class ScheduleGroup;
enum agent_status { agent_created, agent_runnable, agent_started, agent_done, agent_canceled };

}

#define SHARED extern "C" __declspec(dllimport)
SHARED raven_agent *__cdecl raven_agent_make(Concurrency::Scheduler *, Concurrency::ScheduleGroup *, void(__cdecl *run)(void *), void *);
SHARED void __cdecl raven_agent_destroy(raven_agent *);
SHARED Concurrency::ISource<Concurrency::agent_status> *__cdecl raven_agent_status_port(raven_agent *);
SHARED Concurrency::ISource<Concurrency::agent_status> *__cdecl raven_agent_older_port(raven_agent *);
SHARED Concurrency::agent_status __cdecl raven_agent_status(raven_agent *);
SHARED bool __cdecl raven_agent_start(raven_agent *);
SHARED bool __cdecl raven_agent_cancel(raven_agent *);
SHARED bool __cdecl raven_agent_done(raven_agent *);
SHARED Concurrency::agent_status __cdecl raven_agent_wait(raven_agent *, unsigned int);
SHARED void __cdecl raven_agent_wait_for_one(size_t, raven_agent **, Concurrency::agent_status *, size_t *, unsigned int);

namespace Concurrency {

class agent {
public:
	OLDER_EXPORT agent() : shared(raven_agent_make(nullptr, nullptr, run_object, this)) {}
	OLDER_EXPORT agent(Scheduler &scheduler) : shared(raven_agent_make(&scheduler, nullptr, run_object, this)) {}
	OLDER_EXPORT agent(ScheduleGroup &group) : shared(raven_agent_make(nullptr, &group, run_object, this)) {}
	OLDER_EXPORT virtual ~agent()
	{
		raven_agent_destroy(shared);
	}
	OLDER_EXPORT ISource<agent_status> *status_port();
	OLDER_EXPORT bool start();
	OLDER_EXPORT bool cancel();
	OLDER_EXPORT agent_status status();
	OLDER_EXPORT static agent_status __cdecl wait(agent *waited, unsigned int milliseconds);
	OLDER_EXPORT static void __cdecl wait_for_all(size_t count, agent **agents, agent_status *statuses, unsigned int milliseconds);
	OLDER_EXPORT static void __cdecl wait_for_one(size_t count, agent **agents, agent_status &status, size_t &index, unsigned int milliseconds);

protected:
	virtual void run() = 0;
	OLDER_EXPORT bool done();

private:
	static void __cdecl run_object(void *object)
	{
		static_cast<agent *>(object)->run();
	}

	raven_agent *shared;
};
static_assert(sizeof(agent) <= 63 * sizeof(void *));

ISource<agent_status> *agent::status_port()
{
#if RAVEN_CXX_VERSION <= 100
	return raven_agent_older_port(shared);
#else
	return raven_agent_status_port(shared);
#endif
}

agent_status agent::status()
{
	return raven_agent_status(shared);
}

bool agent::start()
{
	return raven_agent_start(shared);
}

bool agent::cancel()
{
	return raven_agent_cancel(shared);
}

bool agent::done()
{
	return raven_agent_done(shared);
}

agent_status agent::wait(agent *waited, unsigned int milliseconds)
{
	if (!waited)
		throw std::invalid_argument("pAgent");
	return raven_agent_wait(waited->shared, milliseconds);
}

void agent::wait_for_all(size_t count, agent **agents, agent_status *statuses, unsigned int milliseconds)
{
	if (!agents)
		throw std::invalid_argument("pAgents");
	for (size_t each = 0; each < count; ++each)
		if (!agents[each])
			throw std::invalid_argument("pAgents");
	const ULONGLONG start = GetTickCount64();
	for (size_t each = 0; each < count; ++each) {
		unsigned int left = milliseconds;
		if (milliseconds != INFINITE) {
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
		throw std::invalid_argument("pAgents");
	std::vector<raven_agent *> all;
	for (size_t each = 0; each < count; ++each) {
		if (!agents[each])
			throw std::invalid_argument("pAgents");
		all.push_back(agents[each]->shared);
	}
	raven_agent_wait_for_one(count, all.data(), &status, &index, milliseconds);
}

}
