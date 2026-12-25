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

/* The names a library exports, for one without a program database. Each is taken to end where the next starts. */
static void load_exports(module *one, const image *from)
{
	enum { FORWARDER = 0x400 };
	const IMAGE_DATA_DIRECTORY *where = &from->directories[IMAGE_DIRECTORY_ENTRY_EXPORT];
	IMAGE_EXPORT_DIRECTORY exports;
	if (!where->VirtualAddress || !image_read(from, where->VirtualAddress, &exports, sizeof exports) || exports.NumberOfNames > 0x100000 ||
		exports.NumberOfFunctions > 0x100000)
		return;
	DWORD *names = grab(exports.NumberOfNames * 4 + 4), *functions = grab(exports.NumberOfFunctions * 4 + 4);
	WORD *ordinals = grab(exports.NumberOfNames * 2 + 2);
	if (names && functions && ordinals && image_read(from, exports.AddressOfNames, names, exports.NumberOfNames * 4) &&
		image_read(from, exports.AddressOfFunctions, functions, exports.NumberOfFunctions * 4) &&
		image_read(from, exports.AddressOfNameOrdinals, ordinals, exports.NumberOfNames * 2))
		for (DWORD i = 0; i < exports.NumberOfNames; ++i) {
			char name[1024];
			if (ordinals[i] >= exports.NumberOfFunctions || !functions[ordinals[i]] || !image_text(from, names[i], name, sizeof name))
				continue;
			const DWORD rva = functions[ordinals[i]];
			symbol *made = append(&one->symbols, sizeof *made);
			if (made)
				*made = (symbol){.rva = rva, .flags = rva - where->VirtualAddress < where->Size ? FORWARDER : SYMFLAG_EXPORT, .tag = TAG_PUBLIC, .index = i + 1,
					.name = keep_text(&one->memory, name, length_of(name))};
		}
	release(names);
	release(functions);
	release(ordinals);
	symbol *symbols = one->symbols.items;
	sort_items(symbols, one->symbols.count, sizeof *symbols, by_place);
	for (DWORD i = 0; i + 1 < one->symbols.count; ++i)
		symbols[i].size = symbols[i + 1].rva - symbols[i].rva;
}

/* The image as the process has it, or its file when the process does not. */
static BOOL open_module(const session *of, const module *one, HANDLE file, image *from)
{
	*from = (image){.process = of->process, .base = one->base};
	if (one->base && image_open(from))
		return TRUE;
	*from = (image){0};
	from->view = map_file(one->image, file, &from->view_size);
	if (!from->view)
		return FALSE;
	if (image_open(from))
		return TRUE;
	UnmapViewOfFile(from->view);
	return FALSE;
}

/* The program database a program says is its own. */
static void read_code_view(module *one, const image *from)
{
	const IMAGE_DATA_DIRECTORY *where = &from->directories[IMAGE_DIRECTORY_ENTRY_DEBUG];
	IMAGE_DEBUG_DIRECTORY entry;
	for (DWORD at = 0; at + sizeof entry <= where->Size && image_read(from, where->VirtualAddress + at, &entry, sizeof entry); at += sizeof entry) {
		struct {
			DWORD kind;
			GUID guid;
			DWORD age;
		} record;
		if (entry.Type != IMAGE_DEBUG_TYPE_CODEVIEW || !entry.AddressOfRawData || !image_read(from, entry.AddressOfRawData, &record, sizeof record) ||
			record.kind != 0x53445352)
			continue;
		one->guid = record.guid;
		one->age = record.age;
		image_text(from, entry.AddressOfRawData + sizeof record, one->code_view, sizeof one->code_view);
		return;
	}
}

void load_symbols(session *of, module *one)
{
	image from;
	if (one->loaded)
		return;
	one->loaded = TRUE;
	one->type = one->virtual ? SymVirtual : SymNone;
	if (one->virtual || !open_module(of, one, NULL, &from))
		return;
	WCHAR path[MAX_PATH];
	if (one->code_view[0] && find_pdb(of, one, path) && load_pdb(one, path)) {
		one->type = SymPdb;
		copy_wide(one->pdb, MAX_PATH, path);
	} else {
		load_exports(one, &from);
		one->type = one->symbols.count ? SymExport : SymNone;
	}
	if (from.view)
		UnmapViewOfFile(from.view);
}
