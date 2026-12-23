/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dde_private.h"
#include "user32_private.h"

CRITICAL_SECTION dde_lock;
static struct instance *every_instance;
static DWORD last_instance = 0xdde0000;
static const WCHAR name_window[] = L"DDEMLMom", conversation_window[] = L"DDEMLConversation";
/* Tells the library's windows of a service that came or went: the first parameter is nonzero for one that came. */
static UINT service_message;

void *dde_allocate(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
void dde_free(void *memory) { HeapFree(GetProcessHeap(), 0, memory); }

struct instance *dde_instance(DWORD id)
{
	struct instance *instance;
	EnterCriticalSection(&dde_lock);
	for (instance = every_instance; instance && instance->id != id; instance = instance->next)
		;
	LeaveCriticalSection(&dde_lock);
	return instance;
}

ATOM dde_copy_atom(ATOM atom)
{
	WCHAR text[256];
	return atom >= 0xc000 && GlobalGetAtomNameW(atom, text, ARRAYSIZE(text)) ? GlobalAddAtomW(text) : atom;
}

/* ---- string handles ---- */

static void keep_string(struct instance *instance, ATOM atom)
{
	struct string_reference *known;
	EnterCriticalSection(&dde_lock);
	for (known = instance->strings; known && known->atom != atom; known = known->next)
		;
	if (!known && (known = dde_allocate(sizeof *known))) {
		known->atom = atom;
		known->next = instance->strings;
		instance->strings = known;
	}
	if (known)
		++known->count;
	LeaveCriticalSection(&dde_lock);
}

static BOOL drop_string(struct instance *instance, ATOM atom)
{
	struct string_reference **at, *known;
	EnterCriticalSection(&dde_lock);
	for (at = &instance->strings; *at && (*at)->atom != atom; at = &(*at)->next)
		;
	known = *at;
	if (known && !--known->count) {
		*at = known->next;
		dde_free(known);
	}
	LeaveCriticalSection(&dde_lock);
	if (known)
		GlobalDeleteAtom(atom);
	return known != NULL;
}

static HSZ make_string(DWORD id, const WCHAR *text)
{
	struct instance *instance = dde_instance(id);
	const int length = text ? lstrlenW(text) : 0;
	ATOM atom;
	if (!instance)
		return NULL;
	if (!length || length > 255) {
		instance->error = DMLERR_INVALIDPARAMETER;
		return NULL;
	}
	atom = GlobalAddAtomW(text);
	if (!atom) {
		instance->error = DMLERR_SYS_ERROR;
		return NULL;
	}
	keep_string(instance, atom);
	return (HSZ)(ULONG_PTR)atom;
}

static HSZ make_narrow_string(DWORD id, const char *text)
{
	WCHAR wide[258] = {0};
	if (text)
		MultiByteToWideChar(CP_ACP, 0, text, -1, wide, ARRAYSIZE(wide) - 1);
	return make_string(id, wide);
}
