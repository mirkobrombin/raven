/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The lists of loaded libraries a process keeps in its environment block, as programs that look for a library without asking walk them, and what
 * those hear who asked to be told about libraries that come and go. */
#include <windows.h>
#include <stddef.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "loaded_libraries_answers.inc"
#endif

typedef struct {
	USHORT length, room;
	WCHAR *text;
} counted;

typedef struct {
	LIST_ENTRY load, memory, start;
	BYTE *base;
	void *entry;
	ULONG size;
	counted full, name;
	ULONG flags;
	USHORT count, tls;
	LIST_ENTRY hash;
	ULONG stamp;
	void *context, *lock, *node;
	LIST_ENTRY node_link;
	void *load_context, *parent, *back;
	void *base_tree[3], *map_tree[3];
	ULONG_PTR original;
	LARGE_INTEGER time;
	ULONG name_hash, reason, options, references;
} library;

typedef struct {
	ULONG length;
	BOOLEAN ready;
	void *handle;
	LIST_ENTRY load, memory, start;
	void *in_progress;
	BOOLEAN ending;
	void *ending_thread;
} loader;

typedef struct {
	ULONG flags;
	const counted *full, *name;
	void *base;
	ULONG size;
} notice;

typedef VOID (CALLBACK *listener)(ULONG, const notice *, void *);

static LONG (NTAPI *listen)(ULONG, listener, void *, void **);
static LONG (NTAPI *forget)(void *);
static loader *list;

static loader *own_loader(void)
{
#ifdef _WIN64
	return *(loader **)(__readgsqword(0x60) + 0x18);
#else
	return *(loader **)(__readfsdword(0x30) + 0x0c);
#endif
}

static BOOL same_name(const counted *name, const char *text)
{
	const int length = lstrlenA(text);
	if (name->length != length * 2)
		return FALSE;
	for (int at = 0; at < length; ++at)
		if ((name->text[at] | 32) != (text[at] | 32))
			return FALSE;
	return TRUE;
}

/* The place of a library in one of the lists, from 0, or -1. */
static int place(const LIST_ENTRY *head, SIZE_T member, const char *name)
{
	int at = 0;
	for (const LIST_ENTRY *link = head->Flink; link != head && at < 500; link = link->Flink, ++at)
		if (same_name(&((const library *)((const BYTE *)link - member))->name, name))
			return at;
	return -1;
}

static const library *named(const char *name)
{
	for (const LIST_ENTRY *link = list->load.Flink; link != &list->load; link = link->Flink)
		if (same_name(&((const library *)link)->name, name))
			return (const library *)link;
	return NULL;
}

/* Whether the entries that share a hash with this one lead round to it again. */
static int round_trip(const LIST_ENTRY *start)
{
	int steps = 0;
	for (const LIST_ENTRY *link = start->Flink; link != start; link = link->Flink)
		if (++steps > 500 || link->Flink->Blink != link)
			return -1;
	return steps > 0;
}

static void show(const char *name)
{
	const library *const found = named(name);
	note("%s: %d", name, found != NULL);
	if (!found) {
		note("\n");
		return;
	}
	const IMAGE_NT_HEADERS *const header = (const IMAGE_NT_HEADERS *)(found->base + ((const IMAGE_DOS_HEADER *)found->base)->e_lfanew);
	WCHAR path[MAX_PATH] = L"";
	const DWORD length = GetModuleFileNameW((HMODULE)found->base, path, MAX_PATH);
	note(" handle %d", GetModuleHandleA(name) == (HMODULE)found->base);
	note(" entry %d", found->entry == (header->OptionalHeader.AddressOfEntryPoint ? found->base + header->OptionalHeader.AddressOfEntryPoint : NULL));
	note(" size %d", found->size == header->OptionalHeader.SizeOfImage);
	note(" stamp %d", found->stamp == header->FileHeader.TimeDateStamp);
	note(" path %d", found->full.length == length * 2);
	note(" %d", !lstrcmpiW(path, found->full.text));
	note(" inside %d", found->name.text == found->full.text + (found->full.length - found->name.length) / 2);
	note(" ends %d", !found->name.text[found->name.length / 2]);
	note(" room %d", found->full.room - found->full.length);
	note(" %d", found->name.room - found->name.length);
	note(" flags %x", (UINT)found->flags);
	note(" count %d", (SHORT)found->count);
	note(" tls %d", (SHORT)found->tls);
	note(" hash %d", round_trip(&found->hash));
	note(" context %d lock %d node %d parent %d reason %d time %d\n", found->context != NULL, found->lock != NULL, found->node != NULL, found->parent != NULL,
		(int)found->reason, found->time.QuadPart != 0);
}

/* The sum of a name by which Windows finds a library's list of those with the same one. */
static UINT sum_of(const counted *name)
{
	UINT sum = 0;
	for (int at = 0; at < name->length / 2; ++at) {
		const WCHAR unit = name->text[at];
		sum = sum * 65599 + (unit >= 'a' && unit <= 'z' ? unit - 32 : unit);
	}
	return sum;
}

static void lists(void)
{
	static const char *const known[] = {"ntdll.dll", "kernel32.dll", "kernelbase.dll", "user32.dll", "gdi32.dll"};
	int all[3] = {0}, wrong = 0, sums = 0;
	list = own_loader();
	note("loader %x ready %d handle %d progress %d ending %d %d\n", (UINT)list->length, list->ready, list->handle != NULL, list->in_progress != NULL, list->ending,
		list->ending_thread != NULL);
	const library *const first = (const library *)list->load.Flink;
	note("first %d", first->base == (BYTE *)GetModuleHandleW(NULL));
	note(" last %d", list->load.Blink->Flink == &list->load);
	note("\n");
	for (const LIST_ENTRY *link = list->load.Flink; link != &list->load; link = link->Flink, ++all[0]) {
		wrong += link->Flink->Blink != link;
		sums += ((const library *)link)->name_hash != sum_of(&((const library *)link)->name);
	}
	for (const LIST_ENTRY *link = list->memory.Flink; link != &list->memory; link = link->Flink, ++all[1])
		wrong += link->Flink->Blink != link;
	for (const LIST_ENTRY *link = list->start.Flink; link != &list->start; link = link->Flink, ++all[2])
		wrong += link->Flink->Blink != link;
	note("same %d started %d wrong %d sums %d\n", all[0] == all[1], all[0] - all[2], wrong, sums);
	for (int at = 0; at < 5; ++at) {
		if (at < 3)
			{
				note("%s", known[at]);
				note(" at %d", place(&list->load, 0, known[at]));
				note(" %d", place(&list->memory, offsetof(library, memory), known[at]));
				note(" %d", place(&list->start, offsetof(library, start), known[at]));
				note("\n");
			}
		show(known[at]);
	}
	const library own = *first;
	note("program: tls %d flags %x count %d reason %d room %d %d parent %d started %d\n", (SHORT)own.tls, (UINT)own.flags, (SHORT)own.count, (int)own.reason,
		own.full.room - own.full.length, own.name.room - own.name.length, own.parent != NULL, own.start.Flink != NULL);
}

static void CALLBACK heard(ULONG reason, const notice *told, void *context)
{
	const library *const entry = named("lz32.dll");
	char name[64];
	int at = 0;
	for (; at < told->name->length / 2 && at < 63; ++at)
		name[at] = (char)told->name->text[at];
	name[at] = 0;
	if (lstrcmpiA(name, "lz32.dll"))
		return;
	note("  heard %d", (int)reason);
	note(" by %d", (int)(INT_PTR)context);
	note(": flags %x", (UINT)told->flags);
	note(" %s", name);
	note(" size %d", told->size == (told->base ? ((const IMAGE_NT_HEADERS *)((const BYTE *)told->base + ((const IMAGE_DOS_HEADER *)told->base)->e_lfanew))->OptionalHeader.SizeOfImage : 0));
	note(" base %d", told->base == (void *)GetModuleHandleA("lz32.dll"));
	note(" listed %d", entry != NULL);
	if (entry)
		{
			note(" same %d", &entry->full == told->full || entry->full.text == told->full->text);
			note(" %d", entry->name.text == told->name->text);
			note(" flags %x", (UINT)entry->flags);
			note(" started %d", place(&list->start, offsetof(library, start), "lz32.dll") >= 0);
		}
	note("\n");
}

static void notices(void)
{
	void *first = (void *)1, *second = (void *)1;
	const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
	listen = (void *)GetProcAddress(ntdll, "LdrRegisterDllNotification");
	forget = (void *)GetProcAddress(ntdll, "LdrUnregisterDllNotification");
	note("no listener %x", (UINT)listen(0, NULL, NULL, &first));
	note(" %d", first == (void *)1);
	note("\n");
	note("no cookie %x\n", (UINT)listen(0, heard, NULL, NULL));
	note("flags %x", (UINT)listen(1, heard, NULL, &first));
	note(" %d", first == (void *)1);
	note("\n");
	note("one %x\n", (UINT)listen(0, heard, (void *)1, &first));
	note("two %x\n", (UINT)listen(0, heard, (void *)2, &second));
	HMODULE library_one = LoadLibraryW(L"lz32.dll");
	note("loaded %d\n", library_one != NULL);
	show("lz32.dll");
	LoadLibraryW(L"lz32.dll");
	show("lz32.dll");
	FreeLibrary(library_one);
	note("freed once %d\n", named("lz32.dll") != NULL);
	FreeLibrary(library_one);
	note("freed twice %d\n", named("lz32.dll") != NULL);
	note("forgotten %x\n", (UINT)forget(first));
	note("again %x\n", (UINT)forget(first));
	note("none %x\n", (UINT)forget(NULL));
	library_one = LoadLibraryExW(L"lz32.dll", NULL, DONT_RESOLVE_DLL_REFERENCES);
	note("only mapped %d\n", library_one != NULL);
	show("lz32.dll");
	FreeLibrary(library_one);
	library_one = LoadLibraryExW(L"lz32.dll", NULL, LOAD_LIBRARY_AS_DATAFILE);
	note("data %d", library_one != NULL);
	note(" %d", named("lz32.dll") != NULL);
	note("\n");
	FreeLibrary(library_one);
	note("forgotten %x\n", (UINT)forget(second));
	library_one = LoadLibraryW(L"lz32.dll");
	note("silence %d\n", library_one != NULL);
}

/* A library that a program takes out of the lists, as some hide theirs, is still found by its address and freed. */
static void hidden(void)
{
	library *const entry = (library *)named("lz32.dll");
	if (!entry)
		return;
	const HMODULE base = (HMODULE)entry->base;
	LIST_ENTRY *const links[] = {&entry->load, &entry->memory, &entry->start};
	for (int at = 0; at < 3; ++at) {
		links[at]->Flink->Blink = links[at]->Blink;
		links[at]->Blink->Flink = links[at]->Flink;
	}
	note("hidden %d", named("lz32.dll") == NULL);
	note(" by address %d", GetProcAddress(base, "LZCopy") != NULL);
	note("\n");
	const HMODULE other = LoadLibraryW(L"version.dll");
	note("another %d", other != NULL);
	note(" listed %d", named("version.dll") != NULL);
	note("\n");
	for (int at = 0; at < 3; ++at) {
		links[at]->Flink->Blink = links[at];
		links[at]->Blink->Flink = links[at];
	}
	note("back %d\n", named("lz32.dll") != NULL);
	note("freed %d", FreeLibrary(base));
	note(" %d", named("lz32.dll") != NULL);
	note("\n");
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	lists();
	notices();
	hidden();
	measured_end();
}
