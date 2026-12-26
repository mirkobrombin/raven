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

void agents(bool oldest)
{
	Agent one;
	build(one);
	say("made: %d", status(OF(one.room)));
	{
		Listener listener;
		OlderListener older;
		ISource<agent_status> *const port = status_port(OF(one.room));
		port->link_target(oldest ? older.block() : &listener);
		say("received: %d", (oldest ? older.heard : listener.heard).next());
		port->unlink_target(oldest ? older.block() : &listener);
	}
	say("finished before it began: %s", thrown([&] { wait_one(one.room, 20); }));
	// Everything the agent becomes reaches what is linked to it.
	{
		Listener listener;
		OlderListener older;
		ITarget<agent_status> *const block = oldest ? older.block() : &listener;
		Heard &heard = oldest ? older.heard : listener.heard;
		status_port(OF(one.room))->link_target(block);
		say("linked: %d", heard.next());
		one.waits = true;
		say("started: %d", start(OF(one.room)));
		say("started again: %d", start(OF(one.room)));
		say("heard: %d", heard.next());
		say("heard: %d", heard.next());
		const bool cancelled = cancel(OF(one.room));
		say("running: %d cancelled %d", status(OF(one.room)), cancelled);
		SetEvent(go_on);
		say("heard: %d", heard.next());
		const agent_status waited = wait_one(one.room, 5000);
		say("waited: %d runs %u", waited, one.runs);
		const bool again = done(OF(one.room));
		say("done again: %d status %d", again, status(OF(one.room)));
		status_port(OF(one.room))->unlink_target(block);
	}
	unmake(OF(one.room));

	Agent stopped;
	build(stopped);
	say("cancelled: %d", cancel(OF(stopped.room)));
	const bool twice = cancel(OF(stopped.room)), started = start(OF(stopped.room));
	say("again: %d started %d", twice, started);
	const agent_status end = wait_one(stopped.room, 5000);
	say("waited: %d runs %u status %d", end, stopped.runs, status(OF(stopped.room)));
	unmake(OF(stopped.room));

	Agent several[4];
	void *all[4];
	for (int each = 0; each < 4; ++each) {
		build(several[each]);
		several[each].stays = each != 2;
		all[each] = several[each].room;
	}
	// The others stay until the first one is found, which begins before them in case there are too few processors for all.
	start(OF(several[2].room));
	for (const int each : {0, 1, 3})
		start(OF(several[each].room));
	agent_status found = agent_created, statuses[4] = {};
	size_t index = 99;
	wait_first(4, all, found, index, 5000);
	say("first: %d of %u", found, static_cast<unsigned>(index));
	SetEvent(all_go_on);
	wait_all(4, all, statuses, 5000);
	ResetEvent(all_go_on);
	say("all: %d %d %d %d", statuses[0], statuses[1], statuses[2], statuses[3]);
	wait_all(4, all, nullptr, 5000);
	for (Agent &agent : several)
		unmake(OF(agent.room));

	say("wait for none: %s", thrown([] { wait_one(nullptr, 1); }));
	say("wait for no list: %s", thrown([] { wait_all(1, nullptr, nullptr, 1); }));
	say("first of no list: %s", thrown([&] { wait_first(1, nullptr, found, index, 1); }));
	void *none[1] = {};
	say("wait for a list of none: %s", thrown([&] { wait_all(1, none, nullptr, 1); }));
	say("first of a list of none: %s", thrown([&] { wait_first(1, none, found, index, 1); }));

	Agent endless;
	build(endless);
	endless.finishes = false;
	start(OF(endless.room));
	say("never done: %s", thrown([&] { wait_one(endless.room, 200); }));
	const agent_status still = status(OF(endless.room));
	const bool ended = done(OF(endless.room));
	say("status: %d done %d then %d", still, ended, status(OF(endless.room)));
	unmake(OF(endless.room));
}

}

// What ended the program, when lines are shown.
LONG CALLBACK fallen(EXCEPTION_POINTERS *told)
{
	const EXCEPTION_RECORD &record = *told->ExceptionRecord;
	if (record.ExceptionCode != EXCEPTION_ACCESS_VIOLATION && record.ExceptionCode != 0xe06d7363)
		return EXCEPTION_CONTINUE_SEARCH;
	void *frames[24];
	const USHORT depth = CaptureStackBackTrace(0, _countof(frames), frames, nullptr);
	printf("exception %lx at %p\n", record.ExceptionCode, record.ExceptionAddress);
	for (USHORT each = 0; each < depth; ++each) {
		HMODULE module = nullptr;
		char name[MAX_PATH] = "?";
		if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<char *>(frames[each]), &module))
			GetModuleFileNameA(module, name, sizeof name);
		const char *const last = strrchr(name, '\\');
		printf("  %s+%Ix\n", last ? last + 1 : name, static_cast<char *>(frames[each]) - reinterpret_cast<char *>(module));
	}
	return EXCEPTION_CONTINUE_SEARCH;
}

int main(int count, char **)
{
	if (count > 1)
		AddVectoredExceptionHandler(1, fallen);
	shown = count > 1;
	go_on = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	all_go_on = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	setvbuf(stdout, nullptr, _IONBF, 0);
	unsigned found = 0;
	for (const char *const name : {"msvcp120.dll", "msvcp110.dll", "msvcp100.dll"}) {
		const HMODULE library = LoadLibraryA(name);
		if (!library || !find(library, make, NAMED("??0agent@Concurrency@@QEAA@XZ", "??0agent@Concurrency@@QAE@XZ")) ||
			!find(library, unmake, NAMED("??1agent@Concurrency@@UEAA@XZ", "??1agent@Concurrency@@UAE@XZ")) ||
			!find(library, status_port, NAMED("?status_port@agent@Concurrency@@QEAAPEAV?$ISource@W4agent_status@Concurrency@@@2@XZ",
				"?status_port@agent@Concurrency@@QAEPAV?$ISource@W4agent_status@Concurrency@@@2@XZ")) ||
			!find(library, status, NAMED("?status@agent@Concurrency@@QEAA?AW4agent_status@2@XZ", "?status@agent@Concurrency@@QAE?AW4agent_status@2@XZ")) ||
			!find(library, start, NAMED("?start@agent@Concurrency@@QEAA_NXZ", "?start@agent@Concurrency@@QAE_NXZ")) ||
			!find(library, cancel, NAMED("?cancel@agent@Concurrency@@QEAA_NXZ", "?cancel@agent@Concurrency@@QAE_NXZ")) ||
			!find(library, done, NAMED("?done@agent@Concurrency@@IEAA_NXZ", "?done@agent@Concurrency@@IAE_NXZ")) ||
			!find(library, wait_one, NAMED("?wait@agent@Concurrency@@SA?AW4agent_status@2@PEAV12@I@Z", "?wait@agent@Concurrency@@SA?AW4agent_status@2@PAV12@I@Z")) ||
			!find(library, wait_all, NAMED("?wait_for_all@agent@Concurrency@@SAX_KPEAPEAV12@PEAW4agent_status@2@I@Z",
				"?wait_for_all@agent@Concurrency@@SAXIPAPAV12@PAW4agent_status@2@I@Z")) ||
			!find(library, wait_first, NAMED("?wait_for_one@agent@Concurrency@@SAX_KPEAPEAV12@AEAW4agent_status@2@AEA_KI@Z",
				"?wait_for_one@agent@Concurrency@@SAXIPAPAV12@AAW4agent_status@2@AAII@Z"))) {
			printf("FAIL %s: error %lu\n", name, GetLastError());
			++different;
			continue;
		}
		++found;
		if (shown)
			printf("== %s\n", name);
		lines = 0;
		agents(!strcmp(name, "msvcp100.dll"));
		if (!shown && lines != _countof(expected) - 1)
			printf("FAIL %s: %u lines\n", name, lines), ++different;
	}
	if (!shown && !different)
		printf("%u checks passed\n", found * lines);
	return different != 0;
}
