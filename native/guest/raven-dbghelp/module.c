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

static DWORD64 take_module(session *of, HANDLE file, const WCHAR *path, const WCHAR *name, DWORD64 base, DWORD size, DWORD flags)
{
	image from = {0};
	module *one;
	for (one = of->modules; one; one = one->next)
		if (base && one->base == base) {
			SetLastError(ERROR_SUCCESS);
			return 0;
		}
	if (!path && !name && !base) {
		SetLastError(ERROR_SUCCESS);
		return 0;
	}
	if (!(one = grab(sizeof *one))) {
		SetLastError(ERROR_NOT_ENOUGH_MEMORY);
		return 0;
	}
	one->base = base;
	one->virtual = (flags & SLMFLAG_VIRTUAL) != 0;
	copy_wide(one->image, MAX_PATH, path ? path : L"");
	copy_wide(one->name, 64, file_part(path ? path : L""));
	if (path)
		for (int i = lstrlenW(one->name); i--;)
			if (one->name[i] == '.') {
				one->name[i] = 0;
				break;
			}
	if (!one->virtual) {
		if (!open_module(of, one, file, &from)) {
			release(one);
			SetLastError(ERROR_NO_MORE_FILES);
			return 0;
		}
		one->base = base ? base : from.preferred;
		one->stamp = from.stamp;
		one->checksum = from.checksum;
		one->machine = from.machine;
		read_code_view(one, &from);
		if (from.view)
			UnmapViewOfFile(from.view);
	}
	one->size = size ? size : from.size;
	module **end = &of->modules;
	while (*end)
		end = &(*end)->next;
	*end = one;
	if (!(symbol_options & SYMOPT_DEFERRED_LOADS))
		load_symbols(of, one);
	SetLastError(ERROR_SUCCESS);
	return one->base;
}

/* The modules the process has now; returns how many. */
static DWORD take_modules(session *of)
{
	DWORD needed = 0, count = 0;
	HMODULE *list = NULL;
	for (int attempt = 0; attempt < 4; ++attempt) {
		const DWORD size = needed + 64 * sizeof *list;
		release(list);
		if (!(list = grab(size)) || !K32EnumProcessModulesEx(of->process, list, size, &needed, LIST_MODULES_ALL)) {
			needed = 0;
			break;
		}
		if (needed <= size)
			break;
	}
	for (; count < needed / sizeof *list; ++count) {
		WCHAR path[MAX_PATH] = L"";
		MODULEINFO about = {0};
		K32GetModuleFileNameExW(of->process, list[count], path, MAX_PATH);
		K32GetModuleInformation(of->process, list[count], &about, sizeof about);
		take_module(of, NULL, path, NULL, (ULONG_PTR)list[count], about.SizeOfImage, 0);
	}
	release(list);
	return count;
}

static void set_path(session *of, WCHAR *path)
{
	release(of->path);
	of->path = path;
}

static WCHAR *path_copy(const WCHAR *path)
{
	path = path ? path : L".";
	const SIZE_T size = ((SIZE_T)lstrlenW(path) + 1) * 2;
	WCHAR *copy = grab(size);
	if (copy)
		memcpy(copy, path, size);
	return copy;
}

API(BOOL) SymInitializeW(HANDLE process, PCWSTR path, WINBOOL invade)
{
	lock_symbols();
	if (session_of(process)) {
		unlock_symbols();
		return set_error(ERROR_INVALID_PARAMETER);
	}
	session *made = grab(sizeof *made);
	if (made) {
		made->process = process;
		made->path = path_copy(path);
		made->next = sessions;
		sessions = made;
		if (invade)
			take_modules(made);
		SetLastError(ERROR_SUCCESS);
	}
	unlock_symbols();
	return made != NULL;
}

API(BOOL) SymInitialize(HANDLE process, PCSTR path, WINBOOL invade)
{
	WCHAR *wide = path ? wide_copy(path) : NULL;
	const BOOL done = SymInitializeW(process, wide, invade);
	const DWORD error = GetLastError();
	release(wide);
	SetLastError(error);
	return done;
}

API(BOOL) SymCleanup(HANDLE process)
{
	lock_symbols();
	session *of = session_of(process), **link = &sessions;
	if (of) {
		while (*link != of)
			link = &(*link)->next;
		*link = of->next;
		while (of->modules) {
			module *next = of->modules->next;
			drop_module(of->modules);
			of->modules = next;
		}
		release(of->path);
		release(of);
	}
	unlock_symbols();
	return of != NULL;
}

API(DWORD) SymSetOptions(DWORD options) { return symbol_options = options; }
API(DWORD) SymGetOptions(void) { return symbol_options; }

static DWORD extended_options;

API(BOOL) SymSetExtendedOption(DWORD option, BOOL value)
{
	const BOOL before = extended_options >> (option & 31) & 1;
	extended_options = (extended_options & ~(1U << (option & 31))) | (value ? 1U << (option & 31) : 0);
	return before;
}

API(BOOL) SymGetExtendedOption(DWORD option) { return extended_options >> (option & 31) & 1; }

API(BOOL) SymSetSearchPathW(HANDLE process, PCWSTR path)
{
	lock_symbols();
	session *of = session_of(process);
	if (of)
		set_path(of, path_copy(path));
	unlock_symbols();
	return of != NULL;
}

API(BOOL) SymSetSearchPath(HANDLE process, PCSTR path)
{
	WCHAR *wide = path ? wide_copy(path) : NULL;
	const BOOL done = SymSetSearchPathW(process, wide);
	release(wide);
	return done;
}

API(BOOL) SymGetSearchPathW(HANDLE process, PWSTR path, DWORD size)
{
	lock_symbols();
	session *of = session_of(process);
	const BOOL fits = of && of->path && (DWORD)lstrlenW(of->path) < size;
	if (fits && path)
		copy_wide(path, size, of->path);
	unlock_symbols();
	return of && (fits && path ? TRUE : set_error(ERROR_INSUFFICIENT_BUFFER));
}

API(BOOL) SymGetSearchPath(HANDLE process, PSTR path, DWORD size)
{
	lock_symbols();
	session *of = session_of(process);
	const BOOL done = of && path && WideCharToMultiByte(CP_ACP, 0, of->path, -1, path, (int)size, NULL, NULL);
	unlock_symbols();
	return of && (done ? TRUE : set_error(ERROR_INSUFFICIENT_BUFFER));
}

API(DWORD64) SymLoadModuleExW(HANDLE process, HANDLE file, PCWSTR path, PCWSTR name, DWORD64 base, DWORD size, PMODLOAD_DATA data, DWORD flags)
{
	lock_symbols();
	session *of = session_of(process);
	const DWORD64 made = of ? take_module(of, file, path, name, base, size, flags) : 0;
	/* The program may ask for its symbols with the name it gives the module, too. */
	if (made && name)
		copy_wide(module_at(of, made)->given_name, 64, name);
	unlock_symbols();
	return made;
}

API(DWORD64) SymLoadModuleEx(HANDLE process, HANDLE file, PCSTR path, PCSTR name, DWORD64 base, DWORD size, PMODLOAD_DATA data, DWORD flags)
{
	WCHAR *wide_path = path ? wide_copy(path) : NULL, *wide_name = name ? wide_copy(name) : NULL;
	const DWORD64 made = SymLoadModuleExW(process, file, wide_path, wide_name, base, size, data, flags);
	const DWORD error = GetLastError();
	release(wide_path);
	release(wide_name);
	SetLastError(error);
	return made;
}

API(DWORD64) SymLoadModule64(HANDLE process, HANDLE file, PCSTR path, PCSTR name, DWORD64 base, DWORD size)
{
	return SymLoadModuleEx(process, file, path, name, base, size, NULL, 0);
}

API(DWORD) SymLoadModule(HANDLE process, HANDLE file, PCSTR path, PCSTR name, DWORD base, DWORD size)
{
	return (DWORD)SymLoadModuleEx(process, file, path, name, base, size, NULL, 0);
}

API(BOOL) SymUnloadModule64(HANDLE process, DWORD64 base)
{
	lock_symbols();
	session *of = session_of(process);
	module **link = of ? &of->modules : NULL, *found = NULL;
	for (; link && *link && !found; link = &(*link)->next)
		if ((*link)->base == base) {
			found = *link;
			*link = found->next;
			drop_module(found);
			break;
		}
	unlock_symbols();
	return found ? TRUE : of ? set_error(ERROR_INVALID_PARAMETER) : FALSE;
}

API(BOOL) SymUnloadModule(HANDLE process, DWORD base) { return SymUnloadModule64(process, base); }

API(BOOL) SymRefreshModuleList(HANDLE process)
{
	lock_symbols();
	session *of = session_of(process);
	/* The number of the new ones. */
	const DWORD count = of ? take_modules(of) : 0;
	unlock_symbols();
	return count;
}

API(DWORD64) SymGetModuleBase64(HANDLE process, DWORD64 address)
{
	lock_symbols();
	session *of = session_of(process);
	const module *one = of ? module_at(of, address) : NULL;
	const DWORD64 base = one ? one->base : 0;
	unlock_symbols();
	return base;
}

API(DWORD) SymGetModuleBase(HANDLE process, DWORD address) { return (DWORD)SymGetModuleBase64(process, address); }

static BOOL describe(HANDLE process, DWORD64 address, IMAGEHLP_MODULEW64 *about)
{
	lock_symbols();
	session *of = session_of(process);
	module *one = of ? module_at(of, address) : NULL;
	if (one) {
		if (!(symbol_options & SYMOPT_DEFERRED_LOADS))
			load_symbols(of, one);
		*about = (IMAGEHLP_MODULEW64){.BaseOfImage = one->base, .ImageSize = one->size, .TimeDateStamp = one->stamp, .CheckSum = one->checksum,
			.SymType = one->loaded ? one->type : SymDeferred, .NumSyms = one->type == SymExport ? one->symbols.count : 0, .CVSig = one->code_view[0] ? 0x53445352 : 0,
			.PdbSig70 = one->guid, .PdbAge = one->age, .PdbUnmatched = one->unmatched, .LineNumbers = one->lines.count != 0, .GlobalSymbols = one->type == SymPdb,
			.Publics = one->type == SymPdb};
		copy_wide(about->ModuleName, ARRAYSIZE(about->ModuleName), one->name);
		copy_wide(about->ImageName, ARRAYSIZE(about->ImageName), one->image);
		copy_wide(about->LoadedImageName, ARRAYSIZE(about->LoadedImageName), one->image);
		copy_wide(about->LoadedPdbName, ARRAYSIZE(about->LoadedPdbName), one->pdb);
		to_wide(about->CVData, ARRAYSIZE(about->CVData), one->code_view);
	}
	unlock_symbols();
	return one != NULL;
}

/* The size the program gives says which version of the structure it has: nothing is written past it. */
API(BOOL) SymGetModuleInfoW64(HANDLE process, DWORD64 address, PIMAGEHLP_MODULEW64 out)
{
	IMAGEHLP_MODULEW64 about;
	const DWORD size = out->SizeOfStruct;
	if (size < offsetof(IMAGEHLP_MODULEW64, LoadedImageName))
		return set_error(ERROR_INVALID_PARAMETER);
	if (!describe(process, address, &about))
		return FALSE;
	about.SizeOfStruct = size;
	memcpy(out, &about, size < sizeof about ? size : sizeof about);
	return TRUE;
}

API(BOOL) SymGetModuleInfo64(HANDLE process, DWORD64 address, PIMAGEHLP_MODULE64 out)
{
	IMAGEHLP_MODULEW64 about;
	const DWORD size = out->SizeOfStruct;
	if (size < offsetof(IMAGEHLP_MODULE64, LoadedImageName))
		return set_error(ERROR_INVALID_PARAMETER);
	if (!describe(process, address, &about))
		return FALSE;
	IMAGEHLP_MODULE64 narrow = {.SizeOfStruct = size, .BaseOfImage = about.BaseOfImage, .ImageSize = about.ImageSize, .TimeDateStamp = about.TimeDateStamp,
		.CheckSum = about.CheckSum, .NumSyms = about.NumSyms, .SymType = about.SymType, .CVSig = about.CVSig, .PdbSig70 = about.PdbSig70, .PdbAge = about.PdbAge,
		.PdbUnmatched = about.PdbUnmatched, .LineNumbers = about.LineNumbers, .GlobalSymbols = about.GlobalSymbols, .Publics = about.Publics};
	to_ansi(narrow.ModuleName, sizeof narrow.ModuleName, about.ModuleName);
	to_ansi(narrow.ImageName, sizeof narrow.ImageName, about.ImageName);
	to_ansi(narrow.LoadedImageName, sizeof narrow.LoadedImageName, about.LoadedImageName);
	to_ansi(narrow.LoadedPdbName, sizeof narrow.LoadedPdbName, about.LoadedPdbName);
	to_ansi(narrow.CVData, sizeof narrow.CVData, about.CVData);
	memcpy(out, &narrow, size < sizeof narrow ? size : sizeof narrow);
	return TRUE;
}

API(BOOL) SymGetModuleInfoW(HANDLE process, DWORD address, PIMAGEHLP_MODULEW out)
{
	IMAGEHLP_MODULEW64 about;
	const DWORD size = out->SizeOfStruct;
	if (size < sizeof(DWORD) * 7)
		return set_error(ERROR_INVALID_PARAMETER);
	if (!describe(process, address, &about))
		return FALSE;
	IMAGEHLP_MODULEW narrow = {.SizeOfStruct = size, .BaseOfImage = (DWORD)about.BaseOfImage, .ImageSize = about.ImageSize, .TimeDateStamp = about.TimeDateStamp,
		.CheckSum = about.CheckSum, .NumSyms = about.NumSyms, .SymType = about.SymType};
	copy_wide(narrow.ModuleName, ARRAYSIZE(narrow.ModuleName), about.ModuleName);
	copy_wide(narrow.ImageName, ARRAYSIZE(narrow.ImageName), about.ImageName);
	copy_wide(narrow.LoadedImageName, ARRAYSIZE(narrow.LoadedImageName), about.LoadedImageName);
	memcpy(out, &narrow, size < sizeof narrow ? size : sizeof narrow);
	return TRUE;
}

API(BOOL) SymGetModuleInfo(HANDLE process, DWORD address, PIMAGEHLP_MODULE out)
{
	IMAGEHLP_MODULEW64 about;
	const DWORD size = out->SizeOfStruct;
	if (size < sizeof(DWORD) * 7)
		return set_error(ERROR_INVALID_PARAMETER);
	if (!describe(process, address, &about))
		return FALSE;
	IMAGEHLP_MODULE narrow = {.SizeOfStruct = size, .BaseOfImage = (DWORD)about.BaseOfImage, .ImageSize = about.ImageSize, .TimeDateStamp = about.TimeDateStamp,
		.CheckSum = about.CheckSum, .NumSyms = about.NumSyms, .SymType = about.SymType};
	to_ansi(narrow.ModuleName, sizeof narrow.ModuleName, about.ModuleName);
	to_ansi(narrow.ImageName, sizeof narrow.ImageName, about.ImageName);
	to_ansi(narrow.LoadedImageName, sizeof narrow.LoadedImageName, about.LoadedImageName);
	memcpy(out, &narrow, size < sizeof narrow ? size : sizeof narrow);
	return TRUE;
}

enum { NARROW, WIDE, NARROW32 };

static BOOL list_modules(HANDLE process, void *callback, void *context, int kind)
{
	lock_symbols();
	session *of = session_of(process);
	for (const module *one = of ? of->modules : NULL, *next; one; one = next) {
		char name[128];
		next = one->next;
		to_ansi(name, sizeof name, one->name);
		if (!(kind == WIDE ? ((PSYM_ENUMMODULES_CALLBACKW64)callback)(one->name, one->base, context) :
				kind == NARROW ? ((PSYM_ENUMMODULES_CALLBACK64)callback)(name, one->base, context) :
				((PSYM_ENUMMODULES_CALLBACK)callback)(name, (ULONG)one->base, context)))
			break;
	}
	unlock_symbols();
	return of != NULL;
}

API(BOOL) SymEnumerateModules64(HANDLE process, PSYM_ENUMMODULES_CALLBACK64 callback, PVOID context) { return list_modules(process, callback, context, NARROW); }
API(BOOL) SymEnumerateModulesW64(HANDLE process, PSYM_ENUMMODULES_CALLBACKW64 callback, PVOID context) { return list_modules(process, callback, context, WIDE); }
API(BOOL) SymEnumerateModules(HANDLE process, PSYM_ENUMMODULES_CALLBACK callback, PVOID context) { return list_modules(process, callback, context, NARROW32); }

/* The modules a process has loaded, whether or not a symbol handler knows them. */
static BOOL list_loaded(HANDLE process, void *callback, void *context, int kind)
{
	session of = {.process = process};
	const DWORD options = symbol_options;
	lock_symbols();
	symbol_options |= SYMOPT_DEFERRED_LOADS;
	take_modules(&of);
	symbol_options = options;
	unlock_symbols();
	const BOOL any = of.modules != NULL;
	BOOL wanted = TRUE;
	while (of.modules) {
		module *one = of.modules;
		char path[MAX_PATH];
		to_ansi(path, sizeof path, one->image);
		if (wanted)
			wanted = kind == WIDE ? ((PENUMLOADED_MODULES_CALLBACKW64)callback)(one->image, one->base, one->size, context) :
				kind == NARROW ? ((PENUMLOADED_MODULES_CALLBACK64)callback)(path, one->base, one->size, context) :
				((PENUMLOADED_MODULES_CALLBACK)callback)(path, (ULONG)one->base, one->size, context);
		of.modules = one->next;
		drop_module(one);
	}
	return any ? TRUE : set_error(ERROR_INVALID_HANDLE);
}

API(BOOL) EnumerateLoadedModules64(HANDLE process, PENUMLOADED_MODULES_CALLBACK64 callback, PVOID context) { return list_loaded(process, callback, context, NARROW); }
API(BOOL) EnumerateLoadedModulesW64(HANDLE process, PENUMLOADED_MODULES_CALLBACKW64 callback, PVOID context) { return list_loaded(process, callback, context, WIDE); }
API(BOOL) EnumerateLoadedModulesEx(HANDLE process, PENUMLOADED_MODULES_CALLBACK64 callback, PVOID context) { return list_loaded(process, callback, context, NARROW); }
API(BOOL) EnumerateLoadedModulesExW(HANDLE process, PENUMLOADED_MODULES_CALLBACKW64 callback, PVOID context) { return list_loaded(process, callback, context, WIDE); }
API(BOOL) EnumerateLoadedModules(HANDLE process, PENUMLOADED_MODULES_CALLBACK callback, PVOID context) { return list_loaded(process, callback, context, NARROW32); }

API(BOOL) SymRegisterCallback64(HANDLE process, PSYMBOL_REGISTERED_CALLBACK64 callback, ULONG64 context)
{
	lock_symbols();
	session *of = session_of(process);
	if (of) {
		of->callback = callback;
		of->callback_context = context;
	}
	unlock_symbols();
	return of != NULL;
}

API(BOOL) SymRegisterCallbackW64(HANDLE process, PSYMBOL_REGISTERED_CALLBACK64 callback, ULONG64 context) { return SymRegisterCallback64(process, callback, context); }

API(BOOL) SymRegisterCallback(HANDLE process, PSYMBOL_REGISTERED_CALLBACK callback, PVOID context)
{
	return SymRegisterCallback64(process, (PSYMBOL_REGISTERED_CALLBACK64)(void *)callback, (ULONG_PTR)context);
}

API(BOOL) SymRegisterFunctionEntryCallback64(HANDLE process, PSYMBOL_FUNCENTRY_CALLBACK64 callback, ULONG64 context)
{
	lock_symbols();
	session *of = session_of(process);
	if (of) {
		of->entries = callback;
		of->entries32 = NULL;
		of->entries_context = context;
	}
	unlock_symbols();
	return of != NULL;
}

API(BOOL) SymRegisterFunctionEntryCallback(HANDLE process, PSYMBOL_FUNCENTRY_CALLBACK callback, PVOID context)
{
	lock_symbols();
	session *of = session_of(process);
	if (of) {
		of->entries = NULL;
		of->entries32 = callback;
		of->entries_context = (ULONG_PTR)context;
	}
	unlock_symbols();
	return of != NULL;
}

API(BOOL) SymSetParentWindow(HWND window) { return TRUE; }
