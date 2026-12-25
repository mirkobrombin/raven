/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dbghelp.h"
#include <psapi.h>

/* The symbol handler of each process, the modules it knows and what is read of them. */

DWORD symbol_options = SYMOPT_UNDNAME;

static CRITICAL_SECTION guard;
static session *sessions;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH) {
		InitializeCriticalSection(&guard);
		DisableThreadLibraryCalls(instance);
	}
	return TRUE;
}

void lock_symbols(void) { EnterCriticalSection(&guard); }
void unlock_symbols(void) { LeaveCriticalSection(&guard); }

session *session_of(HANDLE process)
{
	for (session *at = sessions; at; at = at->next)
		if (at->process == process)
			return at;
	SetLastError(ERROR_INVALID_HANDLE);
	return NULL;
}

module *module_at(session *of, DWORD64 address)
{
	for (module *at = of->modules; at; at = at->next)
		if (address >= at->base && address - at->base < at->size)
			return at;
	SetLastError(ERROR_MOD_NOT_FOUND);
	return NULL;
}

module *module_named(session *of, const char *name, size_t length)
{
	for (module *at = of->modules; at; at = at->next) {
		char own[128];
		for (int given = 0; given < 2; ++given) {
			to_ansi(own, sizeof own, given ? at->given_name : at->name);
			if (length && length_of(own) == length && CompareStringA(LOCALE_INVARIANT, NORM_IGNORECASE, own, (int)length, name, (int)length) == CSTR_EQUAL)
				return at;
		}
	}
	return NULL;
}

static void drop_symbols(module *one)
{
	release(one->symbols.items);
	release(one->lines.items);
	release(one->files.items);
	drop_blocks(&one->memory);
	one->symbols = one->lines = one->files = (table){0};
}

static void drop_module(module *one)
{
	drop_symbols(one);
	release(one);
}

static int by_place(const void *left, const void *right)
{
	const symbol *a = left, *b = right;
	return a->rva != b->rva ? a->rva < b->rva ? -1 : 1 : a->index < b->index ? -1 : a->index > b->index;
}
