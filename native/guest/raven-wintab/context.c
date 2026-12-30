/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The contexts a program opens, and their order. */
#include "wintab.h"

CRITICAL_SECTION contexts_lock;
struct context contexts[CONTEXTS];
/* The handles that are open, from the context on top down. */
static DWORD order[CONTEXTS];
static DWORD last_id = 0x100;

BOOL WINAPI DllMain(HINSTANCE library, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH) {
		InitializeCriticalSection(&contexts_lock);
		DisableThreadLibraryCalls(library);
	} else if (reason == DLL_PROCESS_DETACH && !reserved) {
		for (int index = 0; index < CONTEXTS; ++index)
			if (contexts[index].id)
				RavenTabletWatch(contexts[index].id, NULL, 0, 0);
		DeleteCriticalSection(&contexts_lock);
	}
	return TRUE;
}

/* The lock is held. */
struct context *find_context(HANDLE handle)
{
	for (int index = 0; handle && index < CONTEXTS; ++index)
		if (contexts[index].id == (DWORD)(ULONG_PTR)handle)
			return &contexts[index];
	return NULL;
}

UINT open_contexts(BOOL system)
{
	UINT count = 0;
	EnterCriticalSection(&contexts_lock);
	for (int index = 0; index < CONTEXTS; ++index)
		count += contexts[index].id && (!system || contexts[index].about.settings.options & CXO_SYSTEM);
	LeaveCriticalSection(&contexts_lock);
	return count;
}

static void take_from_order(DWORD id)
{
	int to = 0;
	for (int from = 0; from < CONTEXTS; ++from)
		if (order[from] != id)
			order[to++] = order[from];
	while (to < CONTEXTS)
		order[to++] = 0;
}

static void put_in_order(DWORD id, BOOL top)
{
	int at = 0;
	take_from_order(id);
	if (top)
		memmove(order + 1, order, sizeof(order) - sizeof(order[0]));
	else
		while (at < CONTEXTS - 1 && order[at])
			++at;
	order[at] = id;
}

/* The window hears of the context that changed in the message counted from its base. */
static void tell(const struct context *context, UINT message)
{
	if (context->window)
		PostMessageW(context->window, context->about.settings.message_base + message, context->id, context->about.settings.status);
}

static void watch(struct context *context, DWORD place)
{
	const struct settings *settings = &context->about.settings;
	DWORD flags = RAVEN_TABLET_CONTEXT | place;
	if (context->on)
		flags |= RAVEN_TABLET_ON;
	if (settings->options & CXO_MESSAGES)
		flags |= RAVEN_TABLET_MESSAGES;
	if (settings->options & CXO_CSRMESSAGES)
		flags |= RAVEN_TABLET_CURSOR_MESSAGES;
	if (settings->moves)
		flags |= RAVEN_TABLET_MOVES;
	RavenTabletWatch(context->id, context->window, settings->message_base, flags);
}
