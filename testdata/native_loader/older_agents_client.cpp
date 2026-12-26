// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// Agents of the C++ libraries of Visual C++ 2010, 2012 and 2013: what they tell of themselves, to those who wait and to objects linked to them. The
// libraries' own headers are gone, so the members are found by name and an agent is a room larger than any of them. With an argument the lines are
// shown rather than checked.

#include <Windows.h>

#include <agents.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <stdexcept>

using namespace Concurrency;

#ifdef _WIN64
#define NAMED(wide, narrow) wide
#define SELF void *self
#define OF(object) object
#else
// A member function takes its object in a register; the second one that a fast call uses has no meaning.
#define NAMED(wide, narrow) narrow
#define SELF void *self, int
#define OF(object) object, 0
#endif

namespace {

const char *const expected[] = {
#include "older_agents_lines.inc"
	nullptr};
bool shown;
unsigned lines, different;

void say(const char *format, ...)
{
	char text[512];
	va_list arguments;
	va_start(arguments, format);
	vsnprintf(text, sizeof text, format, arguments);
	va_end(arguments);
	const char *const wanted = lines < _countof(expected) - 1 ? expected[lines] : "";
	++lines;
	if (shown)
		printf("%s\n", text);
	else if (strcmp(text, wanted)) {
		++different;
		printf("FAIL line %u, not \"%s\": %s\n", lines, wanted, text);
	}
}

void *(__fastcall *make)(SELF);
void(__fastcall *unmake)(SELF);
ISource<agent_status> *(__fastcall *status_port)(SELF);
agent_status(__fastcall *status)(SELF);
bool(__fastcall *start)(SELF), (__fastcall *cancel)(SELF), (__fastcall *done)(SELF);
agent_status(__cdecl *wait_one)(void *, unsigned);
void(__cdecl *wait_all)(size_t, void **, agent_status *, unsigned);
void(__cdecl *wait_first)(size_t, void **, agent_status &, size_t &, unsigned);

template <class Function>
bool find(HMODULE library, Function &function, const char *name)
{
	function = reinterpret_cast<Function>(GetProcAddress(library, name));
	return function != nullptr;
}

HANDLE go_on, all_go_on;

// Keeps what a source tells, as a block of the program that is linked to it.
class Heard {
public:
	Heard() : ready(CreateSemaphoreW(nullptr, 0, 8, nullptr)) {}
	~Heard()
	{
		CloseHandle(ready);
	}
	message_status take(message<agent_status> *told, ISource<agent_status> *source, ITarget<agent_status> *block)
	{
		message<agent_status> *const accepted = source->accept(told->msg_id(), block);
		if (!accepted)
			return missed;
		values[count++ % 8] = accepted->payload;
		if (!accepted->remove_ref())
			delete accepted;
		ReleaseSemaphore(ready, 1, nullptr);
		return Concurrency::accepted;
	}
	int next()
	{
		return WaitForSingleObject(ready, 5000) ? -1 : values[read++ % 8];
	}

private:
	HANDLE ready;
	agent_status values[8] = {};
	unsigned count = 0, read = 0;
};

class Listener : public ITarget<agent_status> {
public:
	message_status propagate(message<agent_status> *told, ISource<agent_status> *source) override { return heard.take(told, source, this); }
	message_status send(message<agent_status> *told, ISource<agent_status> *source) override { return heard.take(told, source, this); }
	void link_source(ISource<agent_status> *source) override { source->acquire_ref(this); }
	void unlink_source(ISource<agent_status> *source) override { source->release_ref(this); }
	void unlink_sources() override {}
	Heard heard;
};

// The headers of Visual C++ 2010 had one virtual function less in a block that hears.
class OlderListener {
public:
	virtual ~OlderListener() = default;
	virtual message_status propagate(message<agent_status> *told, ISource<agent_status> *source) { return heard.take(told, source, block()); }
	virtual message_status send(message<agent_status> *told, ISource<agent_status> *source) { return heard.take(told, source, block()); }
	virtual void link_source(ISource<agent_status> *source) { source->acquire_ref(block()); }
	virtual void unlink_source(ISource<agent_status> *source) { source->release_ref(block()); }
	virtual void unlink_sources() {}
	ITarget<agent_status> *block() { return reinterpret_cast<ITarget<agent_status> *>(this); }
	Heard heard;
};

struct Agent {
	void *room[128];
	bool finishes = true, waits = false, stays = false;
	unsigned runs = 0;
};

// In the place of the program's own class: its destructor, which nobody calls here, and what it runs.
void __fastcall no_destructor(SELF) {}
void __fastcall run(SELF)
{
	Agent *const agent = static_cast<Agent *>(self);
	++agent->runs;
	if (agent->waits)
		WaitForSingleObject(go_on, 10000);
	if (agent->stays)
		WaitForSingleObject(all_go_on, 10000);
	if (agent->finishes)
		done(OF(agent->room));
}
void *functions[] = {reinterpret_cast<void *>(no_destructor), reinterpret_cast<void *>(run)};

void build(Agent &agent)
{
	memset(agent.room, 0xcd, sizeof agent.room);
	make(OF(agent.room));
	agent.room[0] = functions;
}

template <class Function>
const char *thrown(Function function)
{
	static char text[200];
	try {
		function();
	} catch (const std::invalid_argument &error) {
		snprintf(text, sizeof text, "invalid_argument %s", error.what());
		return text;
	} catch (const operation_timed_out &) {
		return "timed out";
	} catch (const std::exception &) {
		return "exception";
	}
	return "nothing";
}
