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
