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

/* What each context is to the others, after the order or one of them changed. */
static void refresh(void)
{
	BOOL covered = FALSE;
	for (int index = 0; index < CONTEXTS && order[index]; ++index) {
		struct context *context = find_context((HANDLE)(ULONG_PTR)order[index]);
		if (!context)
			continue;
		context->about.settings.status = (index ? 0 : CXS_ONTOP) | (context->on ? 0 : CXS_DISABLED) | (covered ? CXS_OBSCURED : 0);
		covered = covered || context->on;
	}
}

static void set(struct context *context, const struct description *about)
{
	context->about = *about;
	context->about.name[CONTEXT_NAME - 1] = 0;
	context->about.settings.items &= PK_ALL;
	context->about.settings.relative &= context->about.settings.items;
	context->about.settings.locks = 0;
}

static HANDLE open_context(HWND window, struct description *about, BOOL enable)
{
	struct context *free = NULL;
	const UINT device = about->settings.device, count = tablets();
	/* A context on any tablet names the device -1. The place of one whose window is gone, which its owner can no longer close, is free. */
	if (!IsWindow(window) || !count || (device >= count && device != (UINT)-1))
		return NULL;
	EnterCriticalSection(&contexts_lock);
	for (int index = 0; !free && index < CONTEXTS; ++index)
		if (!contexts[index].id || (contexts[index].window && !IsWindow(contexts[index].window)))
			free = &contexts[index];
	if (free) {
		if (free->id) {
			RavenTabletWatch(free->id, NULL, 0, 0);
			take_from_order(free->id);
		}
		ZeroMemory(free, sizeof(*free));
		free->id = ++last_id;
		free->window = window;
		free->on = enable != 0;
		free->queue = 128;
		set(free, about);
		put_in_order(free->id, TRUE);
		refresh();
		*about = free->about;
		watch(free, RAVEN_TABLET_TOP);
		tell(free, 1);
	}
	LeaveCriticalSection(&contexts_lock);
	return free ? (HANDLE)(ULONG_PTR)free->id : NULL;
}

static void widen(struct description *to, const struct description_narrow *from)
{
	char name[CONTEXT_NAME + 1] = {0};
	memcpy(name, from->name, CONTEXT_NAME - 1);
	ZeroMemory(to->name, sizeof(to->name));
	MultiByteToWideChar(CP_ACP, 0, name, -1, to->name, CONTEXT_NAME);
	to->settings = from->settings;
}

static void narrow(struct description_narrow *to, const struct description *from)
{
	char name[CONTEXT_NAME * 2 + 1] = {0};
	WideCharToMultiByte(CP_ACP, 0, from->name, -1, name, sizeof(name), NULL, NULL);
	name[CONTEXT_NAME - 1] = 0;
	memcpy(to->name, name, CONTEXT_NAME);
	to->settings = from->settings;
}

HANDLE WINAPI WTOpenW(HWND window, struct description *about, BOOL enable)
{
	return about ? open_context(window, about, enable) : NULL;
}

HANDLE WINAPI WTOpenA(HWND window, struct description_narrow *about, BOOL enable)
{
	struct description wide;
	HANDLE made;
	if (!about)
		return NULL;
	widen(&wide, about);
	made = open_context(window, &wide, enable);
	if (made)
		about->settings = wide.settings;
	return made;
}

BOOL WINAPI WTClose(HANDLE handle)
{
	EnterCriticalSection(&contexts_lock);
	struct context *context = find_context(handle);
	if (context) {
		RavenTabletWatch(context->id, NULL, 0, 0);
		take_from_order(context->id);
		tell(context, 2);
		ZeroMemory(context, sizeof(*context));
		refresh();
	}
	LeaveCriticalSection(&contexts_lock);
	return context != NULL;
}

/* A context that is turned on hears only of what comes after. */
BOOL WINAPI WTEnable(HANDLE handle, BOOL enable)
{
	EnterCriticalSection(&contexts_lock);
	struct context *context = find_context(handle);
	if (context && context->on != (enable != 0)) {
		context->on = enable != 0;
		refresh();
		watch(context, 0);
		tell(context, 4);
	}
	LeaveCriticalSection(&contexts_lock);
	return context != NULL;
}

BOOL WINAPI WTOverlap(HANDLE handle, BOOL top)
{
	EnterCriticalSection(&contexts_lock);
	struct context *context = find_context(handle);
	if (context) {
		put_in_order(context->id, top);
		refresh();
		watch(context, top ? RAVEN_TABLET_TOP : RAVEN_TABLET_BOTTOM);
		tell(context, 4);
	}
	LeaveCriticalSection(&contexts_lock);
	return context != NULL;
}

BOOL WINAPI WTGetW(HANDLE handle, struct description *about)
{
	EnterCriticalSection(&contexts_lock);
	const struct context *context = about ? find_context(handle) : NULL;
	if (context)
		*about = context->about;
	LeaveCriticalSection(&contexts_lock);
	return context != NULL;
}

BOOL WINAPI WTGetA(HANDLE handle, struct description_narrow *about)
{
	struct description wide;
	if (!about || !WTGetW(handle, &wide))
		return FALSE;
	narrow(about, &wide);
	return TRUE;
}

BOOL WINAPI WTSetW(HANDLE handle, const struct description *about)
{
	EnterCriticalSection(&contexts_lock);
	struct context *context = about ? find_context(handle) : NULL;
	if (context) {
		set(context, about);
		refresh();
		watch(context, 0);
		tell(context, 3);
	}
	LeaveCriticalSection(&contexts_lock);
	return context != NULL;
}

BOOL WINAPI WTSetA(HANDLE handle, const struct description_narrow *about)
{
	struct description wide;
	if (!about)
		return FALSE;
	widen(&wide, about);
	return WTSetW(handle, &wide);
}

/* A saved context is its description. */
BOOL WINAPI WTSave(HANDLE handle, void *saved)
{
	return WTGetW(handle, saved);
}

HANDLE WINAPI WTRestore(HWND window, const void *saved, BOOL enable)
{
	struct description about;
	if (!saved)
		return NULL;
	memcpy(&about, saved, sizeof(about));
	return WTOpenW(window, &about, enable);
}

/* The dialog where a user would change the context: there is none, which is the answer to one that is cancelled. */
BOOL WINAPI WTConfig(HANDLE handle, HWND window)
{
	return FALSE;
}

BOOL WINAPI WTExtGet(HANDLE handle, UINT extension, void *value)
{
	return FALSE;
}

BOOL WINAPI WTExtSet(HANDLE handle, UINT extension, void *value)
{
	return FALSE;
}
