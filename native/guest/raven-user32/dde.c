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

/* The code page names how the string is given; each form defaults to its own. */
HSZ WINAPI DdeCreateStringHandleW(DWORD id, LPCWSTR text, int page)
{
	return page == CP_WINANSI ? make_narrow_string(id, (const char *)text) : make_string(id, text);
}

HSZ WINAPI DdeCreateStringHandleA(DWORD id, LPCSTR text, int page)
{
	return page == CP_WINUNICODE ? make_string(id, (const WCHAR *)text) : make_narrow_string(id, text);
}

BOOL WINAPI DdeFreeStringHandle(DWORD id, HSZ string)
{
	struct instance *instance = dde_instance(id);
	return instance && drop_string(instance, (ATOM)(ULONG_PTR)string);
}

BOOL WINAPI DdeKeepStringHandle(DWORD id, HSZ string)
{
	struct instance *instance = dde_instance(id);
	WCHAR text[256];
	if (!instance || !string || !GlobalGetAtomNameW((ATOM)(ULONG_PTR)string, text, ARRAYSIZE(text)))
		return FALSE;
	dde_copy_atom((ATOM)(ULONG_PTR)string);
	keep_string(instance, (ATOM)(ULONG_PTR)string);
	return TRUE;
}

/* The length of the handle's string; with a buffer, as much of it as fits before a terminator, and the length copied. */
static DWORD query_string(DWORD id, HSZ string, void *buffer, DWORD room, BOOL wide)
{
	WCHAR text[256];
	char narrow[768];
	DWORD length;
	if (!dde_instance(id) || !string || !GlobalGetAtomNameW((ATOM)(ULONG_PTR)string, text, ARRAYSIZE(text)))
		return 0;
	length = wide ? (DWORD)lstrlenW(text) : (DWORD)WideCharToMultiByte(CP_ACP, 0, text, -1, narrow, sizeof narrow, NULL, NULL) - 1;
	if (!buffer)
		return length;
	if (!room)
		return 0;
	if (length > room - 1)
		length = room - 1;
	if (wide) {
		CopyMemory(buffer, text, length * sizeof *text);
		((WCHAR *)buffer)[length] = 0;
	} else {
		CopyMemory(buffer, narrow, length);
		((char *)buffer)[length] = 0;
	}
	return length;
}

DWORD WINAPI DdeQueryStringW(DWORD id, HSZ string, LPWSTR buffer, DWORD room, int page) { return query_string(id, string, buffer, room, page != CP_WINANSI); }
DWORD WINAPI DdeQueryStringA(DWORD id, HSZ string, LPSTR buffer, DWORD room, int page) { return query_string(id, string, buffer, room, page == CP_WINUNICODE); }

int WINAPI DdeCmpStringHandles(HSZ first, HSZ second) { return first < second ? -1 : first > second; }

/* ---- calls into the program ---- */

HDDEDATA dde_call(struct instance *instance, UINT type, UINT format, struct conversation *conversation, ATOM first, ATOM second, struct data *data,
	ULONG_PTR one, ULONG_PTR two)
{
	HDDEDATA answer;
	if (!instance->callback)
		return NULL;
	++instance->depth;
	if (conversation)
		++conversation->uses;
	answer = instance->callback(type, format, (HCONV)conversation, (HSZ)(ULONG_PTR)first, (HSZ)(ULONG_PTR)second, (HDDEDATA)data, one, two);
	if (conversation)
		dde_release_conversation(conversation);
	--instance->depth;
	return answer;
}

/* ---- conversations ---- */

static struct conversation *find_conversation(HCONV handle)
{
	struct conversation *found = NULL;
	EnterCriticalSection(&dde_lock);
	for (struct instance *instance = every_instance; instance && !found; instance = instance->next)
		for (found = instance->conversations; found && found != (struct conversation *)handle; found = found->next)
			;
	LeaveCriticalSection(&dde_lock);
	return found;
}

struct conversation *dde_conversation(HCONV handle)
{
	struct conversation *found = find_conversation(handle);
	return found && !found->closed ? found : NULL;
}
