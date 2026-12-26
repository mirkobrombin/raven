// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// What programs see of the Concurrency Runtime: locks, events, groups of tasks, cancelling, containers, agents and schedulers. Each line says
// what happened; concurrency_lines.inc holds what the same program says with Microsoft's library, and without arguments the lines are compared.

#include <Windows.h>

#include <agents.h>
#include <concrt.h>
#include <concrtrm.h>
#include <concurrent_queue.h>
#include <concurrent_unordered_map.h>
#include <concurrent_vector.h>
#include <ppl.h>
#include <ppltasks.h>

#include <stdarg.h>
#include <stdio.h>

#include <atomic>
#include <numeric>
#include <stdexcept>
#include <string>
#include <typeinfo>
#include <vector>

#undef Yield

using namespace concurrency;

namespace {

const char *const expected[] = {
#include "concurrency_lines.inc"
	nullptr};
bool comparing;
size_t lines;
int different;

void say(const char *format, ...)
{
	char line[512];
	va_list arguments;
	va_start(arguments, format);
	vsnprintf(line, sizeof(line), format, arguments);
	va_end(arguments);
	const char *wanted = "nothing";
	if (comparing) {
		if (lines < _countof(expected) - 1)
			wanted = expected[lines];
		++lines;
		if (!strcmp(line, wanted))
			return;
		++different;
		printf("FAIL line %u, not \"%s\": ", static_cast<unsigned>(lines), wanted);
	}
	puts(line);
	fflush(stdout);
}

template <class Function>
void attempt(const char *name, Function function)
{
	try {
		function();
		say("%s: done", name);
	} catch (const scheduler_resource_allocation_error &error) {
		say("%s: %s \"%s\" %08lx", name, typeid(error).name(), error.what(), error.get_error_code());
	} catch (const std::exception &error) {
		say("%s: %s \"%s\"", name, typeid(error).name(), error.what());
	} catch (int number) {
		say("%s: number %d", name, number);
	}
}
