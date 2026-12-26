/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dbghelp.h"
#include "../raven-crt/undecorate.h"

/* Symbols and source lines, asked for by address, by name or one after the other. */

enum { ADDED = 0x1000, ADDED_INDEX = 0x80000000 };

/* The expressions of names: * for any letters, ? for one, a set in brackets, # for the letter before it any number of times and + for at
 * least once; a backslash takes the meaning off the next. */
static BOOL match_one(const char **mask, char letter, int sensitive)
{
	const char *at = *mask;
	BOOL found = FALSE;
	const char wanted[2] = {letter, 0};
	if (*at == '[') {
		for (++at; *at && *at != ']'; ++at) {
			if (at[1] == '-' && at[2] && at[2] != ']') {
				found |= letter >= at[0] && letter <= at[2];
				at += 2;
			} else
				found |= same_text((const char[]){*at, 0}, wanted, sensitive);
		}
		*mask = *at ? at + 1 : at;
		return found && letter;
	}
	if (*at == '\\' && at[1])
		++at;
	else if (*at == '?') {
		*mask = at + 1;
		return letter != 0;
	}
	*mask = at + 1;
	return letter && same_text((const char[]){*at, 0}, wanted, sensitive);
}

BOOL match_text(const char *text, const char *mask, int sensitive)
{
	while (*mask) {
		if (*mask == '*') {
			while (*mask == '*')
				++mask;
			for (;; ++text) {
				if (match_text(text, mask, sensitive))
					return TRUE;
				if (!*text)
					return FALSE;
			}
		}
		const char *next = mask;
		const BOOL same = match_one(&next, *text, sensitive);
		if (*next == '#' || *next == '+') {
			const BOOL needed = *next == '+';
			if (needed && !same)
				return FALSE;
			for (int count = 0;; ++count) {
				if ((count || !needed) && match_text(text, next + 1, sensitive))
					return TRUE;
				const char *again = mask;
				if (!match_one(&again, *text, sensitive))
					return FALSE;
				++text;
			}
		}
		if (!same)
			return FALSE;
		mask = next;
		++text;
	}
	return !*text;
}

API(BOOL) SymMatchString(PCSTR text, PCSTR mask, WINBOOL sensitive)
{
	return text && mask ? match_text(text, mask, sensitive) : set_error(ERROR_INVALID_HANDLE);
}

API(BOOL) SymMatchStringA(PCSTR text, PCSTR mask, WINBOOL sensitive) { return SymMatchString(text, mask, sensitive); }

API(BOOL) SymMatchStringW(PCWSTR text, PCWSTR mask, WINBOOL sensitive)
{
	char narrow[1024], pattern[1024];
	if (!text || !mask)
		return set_error(ERROR_INVALID_HANDLE);
	to_ansi(narrow, sizeof narrow, text);
	to_ansi(pattern, sizeof pattern, mask);
	return match_text(narrow, pattern, sensitive);
}

static WCHAR path_letter(WCHAR letter) { return letter == '/' ? '\\' : (WCHAR)(ULONG_PTR)CharUpperW((WCHAR *)(ULONG_PTR)letter); }

/* Whether a path ends as another does; where the two stop being the same is told. */
API(BOOL) SymMatchFileNameW(PCWSTR name, PCWSTR match, PWSTR *name_stop, PWSTR *match_stop)
{
	const WCHAR *left = name + lstrlenW(name) - 1, *right = match + lstrlenW(match) - 1;
	while (left >= name && right >= match && path_letter(*left) == path_letter(*right)) {
		--left;
		--right;
	}
	if (name_stop)
		*name_stop = (WCHAR *)left;
	if (match_stop)
		*match_stop = (WCHAR *)right;
	return right < match;
}

API(BOOL) SymMatchFileName(PCSTR name, PCSTR match, PSTR *name_stop, PSTR *match_stop)
{
	const char *left = name + length_of(name) - 1, *right = match + length_of(match) - 1;
	while (left >= name && right >= match && path_letter((BYTE)*left) == path_letter((BYTE)*right)) {
		--left;
		--right;
	}
	if (name_stop)
		*name_stop = (char *)left;
	if (match_stop)
		*match_stop = (char *)right;
	return right < match;
}

static size_t readable(const char *name, char *out, size_t size, DWORD flags)
{
	void *room = *name == '?' || (flags & UNDECORATE_TYPE_ONLY) ? HeapAlloc(GetProcessHeap(), 0, UNDECORATE_ROOM) : NULL;
	size_t length = room ? undecorate(name, out, size, flags, room) : 0;
	release(room);
	if (!length) {
		length = copy_text(out, size, name);
		if (length >= size)
			length = size - 1;
	}
	return length;
}

API(DWORD) UnDecorateSymbolName(PCSTR name, PSTR out, DWORD size, DWORD flags)
{
	if (!name || !out || !size) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return 0;
	}
	return (DWORD)readable(name, out, size, flags);
}

API(DWORD) UnDecorateSymbolNameW(PCWSTR name, PWSTR out, DWORD size, DWORD flags)
{
	DWORD length = 0;
	if (!name || !out || !size) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return 0;
	}
	char *narrow = grab(8192 + 8192);
	if (narrow) {
		to_ansi(narrow, 8192, name);
		readable(narrow, narrow + 8192, 8192, flags);
		to_wide(out, (int)size, narrow + 8192);
		length = (DWORD)lstrlenW(out);
		release(narrow);
	}
	return length;
}

/* The name a symbol is shown with: names of the linker and exported ones lose what the compiler added. */
static const char *shown(const symbol *one, char *room, size_t size)
{
	if (!(symbol_options & SYMOPT_UNDNAME) || one->tag != TAG_PUBLIC)
		return one->name;
	if (*one->name == '?') {
		readable(one->name, room, size, UNDECORATE_NAME_ONLY);
		return room;
	}
	return one->name + one->lead;
}

typedef struct found {
	module *in;
	const symbol *one;
} found;

static BOOL wanted_kind(const symbol *one)
{
	return !(one->tag == TAG_PUBLIC ? symbol_options & SYMOPT_NO_PUBLICS : symbol_options & SYMOPT_PUBLICS_ONLY);
}

/* The symbol an address is in, or the last one before it. */
static const symbol *symbol_at(const module *in, DWORD rva)
{
	const symbol *symbols = in->symbols.items, *before = NULL;
	DWORD low = 0, high = in->symbols.count;
	while (low < high) {
		const DWORD middle = low + (high - low) / 2;
		if (symbols[middle].rva <= rva)
			low = middle + 1;
		else
			high = middle;
	}
	for (DWORD tried = 0; low-- && tried < 64; ++tried) {
		if (!wanted_kind(&symbols[low]))
			continue;
		if (rva - symbols[low].rva < symbols[low].size)
			return &symbols[low];
		/* Of names for one place the first stands. */
		if (!before || symbols[low].rva == before->rva)
			before = &symbols[low];
	}
	/* In front of the first one of a database there is that one. */
	for (DWORD i = 0; !before && in->type == SymPdb && i < in->symbols.count && i < 64; ++i)
		if (wanted_kind(&symbols[i]))
			before = &symbols[i];
	return before;
}

static BOOL find_address(HANDLE process, DWORD64 address, found *result)
{
	session *of = session_of(process);
	*result = (found){0};
	if (!of || !(result->in = module_at(of, address)))
		return FALSE;
	load_symbols(of, result->in);
	result->one = symbol_at(result->in, (DWORD)(address - result->in->base));
	return result->one ? TRUE : set_error(ERROR_INVALID_ADDRESS);
}

static const symbol *symbol_named(const module *in, const char *name)
{
	const int sensitive = !(symbol_options & SYMOPT_CASE_INSENSITIVE);
	const symbol *symbols = in->symbols.items;
	for (DWORD i = 0; i < in->symbols.count; ++i) {
		char room[1024];
		if (wanted_kind(&symbols[i]) && (same_text(symbols[i].name, name, sensitive) || ((*symbols[i].name == '?' || symbols[i].lead) && same_text(shown(&symbols[i], room, sizeof room), name, sensitive))))
			return &symbols[i];
	}
	return NULL;
}

/* A name may start with that of its module and an exclamation mark. */
static BOOL find_name(HANDLE process, const char *name, found *result)
{
	session *of = session_of(process);
	const char *mark = name;
	*result = (found){0};
	if (!of)
		return FALSE;
	while (*mark && *mark != '!')
		++mark;
	if (*mark) {
		if (!(result->in = module_named(of, name, (size_t)(mark - name))))
			return set_error(ERROR_MOD_NOT_FOUND);
		load_symbols(of, result->in);
		result->one = symbol_named(result->in, mark + 1);
		return result->one ? TRUE : set_error(ERROR_NOT_FOUND);
	}
	for (module *in = of->modules; in; in = in->next) {
		load_symbols(of, in);
		if ((result->one = symbol_named(in, name))) {
			result->in = in;
			return TRUE;
		}
	}
	return set_error(ERROR_MOD_NOT_FOUND);
}

static BOOL fill(const found *from, SYMBOL_INFO *out)
{
	char room[1024];
	const char *name = shown(from->one, room, sizeof room);
	out->TypeIndex = from->one->type;
	out->Reserved[0] = out->Reserved[1] = 0;
	/* The header calls the index of the symbol "info". */
	out->info = from->one->index;
	out->Size = from->one->size;
	/* An export does not say. */
	out->ModBase = from->one->flags & (SYMFLAG_EXPORT | SYMFLAG_FORWARDER) ? 0 : from->in->base;
	out->Flags = from->one->flags;
	out->Value = 0;
	out->Address = from->in->base + from->one->rva;
	out->Register = out->Scope = 0;
	out->Tag = from->one->tag;
	out->NameLen = (ULONG)length_of(name);
	if (out->MaxNameLen) {
		copy_text(out->Name, out->MaxNameLen, name);
		if (out->NameLen > out->MaxNameLen)
			out->NameLen = out->MaxNameLen;
	}
	return TRUE;
}

static BOOL fill_wide(const found *from, SYMBOL_INFOW *out)
{
	char room[sizeof(SYMBOL_INFO) + 1024];
	SYMBOL_INFO *narrow = (SYMBOL_INFO *)room;
	narrow->SizeOfStruct = sizeof *narrow;
	narrow->MaxNameLen = 1024;
	fill(from, narrow);
	const ULONG capacity = out->MaxNameLen;
	const ULONG size = out->SizeOfStruct;
	/* The two are the same but for the letters of the name. */
	memcpy(out, narrow, offsetof(SYMBOL_INFO, Name));
	out->SizeOfStruct = size;
	out->MaxNameLen = capacity;
	if (capacity) {
		to_wide(out->Name, (int)capacity, narrow->Name);
		if (out->NameLen > capacity)
			out->NameLen = capacity;
	}
	return TRUE;
}

API(BOOL) SymFromAddr(HANDLE process, DWORD64 address, PDWORD64 displacement, PSYMBOL_INFO out)
{
	found at;
	if (out->SizeOfStruct < sizeof *out)
		return set_error(ERROR_INVALID_PARAMETER);
	lock_symbols();
	const BOOL done = find_address(process, address, &at) && fill(&at, out);
	if (done && displacement)
		*displacement = address - at.in->base - at.one->rva;
	unlock_symbols();
	return done;
}

API(BOOL) SymFromAddrW(HANDLE process, DWORD64 address, PDWORD64 displacement, PSYMBOL_INFOW out)
{
	found at;
	if (out->SizeOfStruct < sizeof *out)
		return set_error(ERROR_INVALID_PARAMETER);
	lock_symbols();
	const BOOL done = find_address(process, address, &at) && fill_wide(&at, out);
	if (done && displacement)
		*displacement = address - at.in->base - at.one->rva;
	unlock_symbols();
	return done;
}

/* Code put into a caller is not told from the caller's own. */
API(BOOL) SymFromInlineContext(HANDLE process, DWORD64 address, ULONG context, PDWORD64 displacement, PSYMBOL_INFO out)
{
	return SymFromAddr(process, address, displacement, out);
}

API(BOOL) SymFromInlineContextW(HANDLE process, DWORD64 address, ULONG context, PDWORD64 displacement, PSYMBOL_INFOW out)
{
	return SymFromAddrW(process, address, displacement, out);
}

API(DWORD) SymAddrIncludeInlineTrace(HANDLE process, DWORD64 address) { return 0; }

API(BOOL) SymQueryInlineTrace(HANDLE process, DWORD64 start, DWORD start_context, DWORD64 start_return, DWORD64 address, DWORD *context, DWORD *index)
{
	*context = *index = 0;
	return set_error(ERROR_NOT_FOUND);
}

API(BOOL) SymFromName(HANDLE process, PCSTR name, PSYMBOL_INFO out)
{
	found at;
	if (out->SizeOfStruct < sizeof *out || !name || !*name)
		return set_error(ERROR_INVALID_PARAMETER);
	lock_symbols();
	const BOOL done = find_name(process, name, &at) && fill(&at, out);
	unlock_symbols();
	return done;
}

API(BOOL) SymFromNameW(HANDLE process, PCWSTR name, PSYMBOL_INFOW out)
{
	char narrow[1024];
	found at;
	if (out->SizeOfStruct < sizeof *out || !name || !*name)
		return set_error(ERROR_INVALID_PARAMETER);
	to_ansi(narrow, sizeof narrow, name);
	lock_symbols();
	const BOOL done = find_name(process, narrow, &at) && fill_wide(&at, out);
	unlock_symbols();
	return done;
}

static BOOL find_index(HANDLE process, DWORD64 base, DWORD index, found *result)
{
	session *of = session_of(process);
	if (!of || !(result->in = module_at(of, base)))
		return FALSE;
	load_symbols(of, result->in);
	for (DWORD i = 0; i < result->in->symbols.count; ++i) {
		result->one = (const symbol *)result->in->symbols.items + i;
		if (result->one->index == index)
			return TRUE;
	}
	return set_error(ERROR_INVALID_PARAMETER);
}

API(BOOL) SymFromIndex(HANDLE process, ULONG64 base, DWORD index, PSYMBOL_INFO out)
{
	found at;
	lock_symbols();
	const BOOL done = find_index(process, base, index, &at) && fill(&at, out);
	unlock_symbols();
	return done;
}

API(BOOL) SymFromIndexW(HANDLE process, ULONG64 base, DWORD index, PSYMBOL_INFOW out)
{
	found at;
	lock_symbols();
	const BOOL done = find_index(process, base, index, &at) && fill_wide(&at, out);
	unlock_symbols();
	return done;
}

API(BOOL) SymFromToken(HANDLE process, DWORD64 base, DWORD token, PSYMBOL_INFO out) { return set_error(ERROR_NOT_FOUND); }
API(BOOL) SymFromTokenW(HANDLE process, DWORD64 base, DWORD token, PSYMBOL_INFOW out) { return set_error(ERROR_NOT_FOUND); }

/* The next symbol or the one before; the ends stay where they are. */
static BOOL step(HANDLE process, DWORD64 address, int by, found *result)
{
	if (!find_address(process, address, result))
		return FALSE;
	const symbol *first = result->in->symbols.items, *next = result->one + by;
	if (next >= first && next < first + result->in->symbols.count)
		result->one = next;
	return TRUE;
}

#define STEPS(name, by) \
	API(BOOL) name(HANDLE process, PSYMBOL_INFO out) \
	{ \
		found at; \
		lock_symbols(); \
		const BOOL done = step(process, out->Address, by, &at) && fill(&at, out); \
		unlock_symbols(); \
		return done; \
	} \
	API(BOOL) name##W(HANDLE process, PSYMBOL_INFOW out) \
	{ \
		found at; \
		lock_symbols(); \
		const BOOL done = step(process, out->Address, by, &at) && fill_wide(&at, out); \
		unlock_symbols(); \
		return done; \
	}
STEPS(SymNext, 1)
STEPS(SymPrev, -1)

/* The older structures, with 64-bit or 32-bit addresses. */
#define FILLS(function, structure, address_type) \
	static BOOL function(const found *from, structure *out) \
	{ \
		char room[1024]; \
		out->Address = (address_type)(from->in->base + from->one->rva); \
		out->Size = from->one->size; \
		out->Flags = from->one->flags; \
		if (out->MaxNameLength) \
			copy_text(out->Name, out->MaxNameLength, shown(from->one, room, sizeof room)); \
		return TRUE; \
	}
FILLS(fill_older, IMAGEHLP_SYMBOL64, DWORD64)
FILLS(fill_oldest, IMAGEHLP_SYMBOL, DWORD)

#define OLDER(suffix, structure, address_type, filler) \
	API(BOOL) SymGetSymFromAddr##suffix(HANDLE process, address_type address, address_type *displacement, structure *out) \
	{ \
		found at; \
		if (out->SizeOfStruct < offsetof(structure, Name)) \
			return set_error(ERROR_INVALID_PARAMETER); \
		lock_symbols(); \
		const BOOL done = find_address(process, address, &at) && filler(&at, out); \
		if (done && displacement) \
			*displacement = (address_type)(address - at.in->base - at.one->rva); \
		unlock_symbols(); \
		return done; \
	} \
	API(BOOL) SymGetSymFromName##suffix(HANDLE process, PCSTR name, structure *out) \
	{ \
		found at; \
		if (out->SizeOfStruct < offsetof(structure, Name)) \
			return set_error(ERROR_INVALID_PARAMETER); \
		lock_symbols(); \
		const BOOL done = find_name(process, name, &at) && filler(&at, out); \
		unlock_symbols(); \
		return done; \
	} \
	API(BOOL) SymGetSymNext##suffix(HANDLE process, structure *out) \
	{ \
		found at; \
		lock_symbols(); \
		const BOOL done = step(process, out->Address, 1, &at) && filler(&at, out); \
		unlock_symbols(); \
		return done; \
	} \
	API(BOOL) SymGetSymPrev##suffix(HANDLE process, structure *out) \
	{ \
		found at; \
		lock_symbols(); \
		const BOOL done = step(process, out->Address, -1, &at) && filler(&at, out); \
		unlock_symbols(); \
		return done; \
	} \
	API(BOOL) SymUnDName##suffix(structure *from, PSTR out, DWORD size) { return UnDecorateSymbolName(from->Name, out, size, UNDECORATE_NAME_ONLY) != 0; }
OLDER(64, IMAGEHLP_SYMBOL64, DWORD64, fill_older)
OLDER(, IMAGEHLP_SYMBOL, DWORD, fill_oldest)

/* What a program is called with for each symbol. */
typedef struct visit {
	enum { BY_INFO, BY_INFO_WIDE, BY_NAME, BY_NAME_WIDE, BY_NAME32, BY_NAME32_WIDE } kind;
	void *callback, *context;
} visit;

static BOOL tell(const visit *by, const found *at)
{
	char room[sizeof(SYMBOL_INFOW) + 2048], text[1024];
	WCHAR wide[1024];
	const DWORD64 address = at->in->base + at->one->rva;
	if (by->kind == BY_INFO) {
		SYMBOL_INFO *about = (SYMBOL_INFO *)room;
		about->SizeOfStruct = sizeof *about;
		about->MaxNameLen = 1024;
		fill(at, about);
		return ((PSYM_ENUMERATESYMBOLS_CALLBACK)by->callback)(about, about->Size, by->context);
	}
	if (by->kind == BY_INFO_WIDE) {
		SYMBOL_INFOW *about = (SYMBOL_INFOW *)room;
		about->SizeOfStruct = sizeof *about;
		about->MaxNameLen = 1024;
		fill_wide(at, about);
		return ((PSYM_ENUMERATESYMBOLS_CALLBACKW)by->callback)(about, about->Size, by->context);
	}
	const char *name = shown(at->one, text, sizeof text);
	to_wide(wide, ARRAYSIZE(wide), name);
	switch (by->kind) {
	case BY_NAME: return ((PSYM_ENUMSYMBOLS_CALLBACK64)by->callback)((PSTR)name, address, at->one->size, by->context);
	case BY_NAME_WIDE: return ((PSYM_ENUMSYMBOLS_CALLBACK64W)by->callback)(wide, address, at->one->size, by->context);
	case BY_NAME32: return ((PSYM_ENUMSYMBOLS_CALLBACK)by->callback)((PSTR)name, (ULONG)address, at->one->size, by->context);
	default: return ((PSYM_ENUMSYMBOLS_CALLBACKW)by->callback)(wide, (ULONG)address, at->one->size, by->context);
	}
}

static BOOL visit_symbols(HANDLE process, DWORD64 base, const char *mask, DWORD tag, const visit *by)
{
	char modules[256] = "";
	const char *mark = mask ? mask : "*";
	BOOL wanted = TRUE;
	lock_symbols();
	session *of = session_of(process);
	if (!of) {
		unlock_symbols();
		return FALSE;
	}
	for (const char *at = mark; !base && *at; ++at)
		if (*at == '!') {
			copy_text(modules, (size_t)(at - mark) + 1 < sizeof modules ? (size_t)(at - mark) + 1 : sizeof modules, mark);
			mark = at + 1;
			break;
		}
	if (!base && !modules[0] && !(base = of->scope)) {
		unlock_symbols();
		return set_error(ERROR_SCOPE_NOT_FOUND);
	}
	for (module *in = of->modules, *next; in && wanted; in = next) {
		char own[128], given[128];
		next = in->next;
		to_ansi(own, sizeof own, in->name);
		to_ansi(given, sizeof given, in->given_name);
		if (base ? base < in->base || base - in->base >= in->size : !match_text(own, modules, 0) && !(*given && match_text(given, modules, 0)))
			continue;
		load_symbols(of, in);
		for (DWORD i = 0; i < in->symbols.count && wanted; ++i) {
			char text[1024];
			const found at = {in, (const symbol *)in->symbols.items + i};
			if (wanted_kind(at.one) && (!tag || at.one->tag == tag) && match_text(shown(at.one, text, sizeof text), *mark ? mark : "*", !(symbol_options & SYMOPT_CASE_INSENSITIVE)))
				wanted = tell(by, &at);
		}
	}
	unlock_symbols();
	return TRUE;
}

static BOOL visit_wide(HANDLE process, DWORD64 base, const WCHAR *mask, DWORD tag, const visit *by)
{
	char narrow[1024];
	if (mask)
		to_ansi(narrow, sizeof narrow, mask);
	return visit_symbols(process, base, mask ? narrow : NULL, tag, by);
}

API(BOOL) SymEnumSymbols(HANDLE process, ULONG64 base, PCSTR mask, PSYM_ENUMERATESYMBOLS_CALLBACK callback, PVOID context)
{
	return visit_symbols(process, base, mask, 0, &(visit){BY_INFO, callback, context});
}

API(BOOL) SymEnumSymbolsW(HANDLE process, ULONG64 base, PCWSTR mask, PSYM_ENUMERATESYMBOLS_CALLBACKW callback, PVOID context)
{
	return visit_wide(process, base, mask, 0, &(visit){BY_INFO_WIDE, callback, context});
}

API(BOOL) SymEnumSymbolsEx(HANDLE process, ULONG64 base, PCSTR mask, PSYM_ENUMERATESYMBOLS_CALLBACK callback, PVOID context, DWORD options)
{
	return SymEnumSymbols(process, base, mask, callback, context);
}

API(BOOL) SymEnumSymbolsExW(HANDLE process, ULONG64 base, PCWSTR mask, PSYM_ENUMERATESYMBOLS_CALLBACKW callback, PVOID context, DWORD options)
{
	return SymEnumSymbolsW(process, base, mask, callback, context);
}

API(BOOL) SymEnumSym(HANDLE process, ULONG64 base, PSYM_ENUMERATESYMBOLS_CALLBACK callback, PVOID context) { return SymEnumSymbols(process, base, NULL, callback, context); }

API(BOOL) SymEnumerateSymbols64(HANDLE process, DWORD64 base, PSYM_ENUMSYMBOLS_CALLBACK64 callback, PVOID context)
{
	return visit_symbols(process, base, NULL, 0, &(visit){BY_NAME, callback, context});
}

API(BOOL) SymEnumerateSymbolsW64(HANDLE process, DWORD64 base, PSYM_ENUMSYMBOLS_CALLBACK64W callback, PVOID context)
{
	return visit_symbols(process, base, NULL, 0, &(visit){BY_NAME_WIDE, callback, context});
}

API(BOOL) SymEnumerateSymbols(HANDLE process, DWORD base, PSYM_ENUMSYMBOLS_CALLBACK callback, PVOID context)
{
	return visit_symbols(process, base, NULL, 0, &(visit){BY_NAME32, callback, context});
}

API(BOOL) SymEnumerateSymbolsW(HANDLE process, DWORD base, PSYM_ENUMSYMBOLS_CALLBACKW callback, PVOID context)
{
	return visit_symbols(process, base, NULL, 0, &(visit){BY_NAME32_WIDE, callback, context});
}

API(BOOL) SymSearch(HANDLE process, ULONG64 base, DWORD index, DWORD tag, PCSTR mask, DWORD64 address, PSYM_ENUMERATESYMBOLS_CALLBACK callback, PVOID context, DWORD options)
{
	return visit_symbols(process, address ? address : base, mask, tag, &(visit){BY_INFO, callback, context});
}

API(BOOL) SymSearchW(HANDLE process, ULONG64 base, DWORD index, DWORD tag, PCWSTR mask, DWORD64 address, PSYM_ENUMERATESYMBOLS_CALLBACKW callback, PVOID context, DWORD options)
{
	return visit_wide(process, address ? address : base, mask, tag, &(visit){BY_INFO_WIDE, callback, context});
}

static BOOL visit_address(HANDLE process, DWORD64 address, const visit *by)
{
	found at;
	lock_symbols();
	const BOOL done = find_address(process, address, &at);
	if (done) {
		const symbol *end = (const symbol *)at.in->symbols.items + at.in->symbols.count;
		const DWORD rva = at.one->rva;
		for (; at.one < end && at.one->rva == rva && tell(by, &at); ++at.one)
			;
	}
	unlock_symbols();
	return done;
}

API(BOOL) SymEnumSymbolsForAddr(HANDLE process, DWORD64 address, PSYM_ENUMERATESYMBOLS_CALLBACK callback, PVOID context)
{
	return visit_address(process, address, &(visit){BY_INFO, callback, context});
}

API(BOOL) SymEnumSymbolsForAddrW(HANDLE process, DWORD64 address, PSYM_ENUMERATESYMBOLS_CALLBACKW callback, PVOID context)
{
	return visit_address(process, address, &(visit){BY_INFO_WIDE, callback, context});
}

/* The functions and data of a program database say which type they have, but the types themselves are not read. */
API(BOOL) SymGetTypeInfo(HANDLE process, DWORD64 base, ULONG index, IMAGEHLP_SYMBOL_TYPE_INFO what, PVOID out)
{
	found at;
	lock_symbols();
	BOOL done = find_index(process, base, index, &at);
	if (done && at.in->type != SymPdb)
		done = set_error((DWORD)E_INVALIDARG);
	if (done)
		switch ((int)what) {
		case TI_GET_SYMTAG: *(DWORD *)out = at.one->tag; break;
		case TI_GET_SYMNAME: {
			char text[1024];
			const char *name = shown(at.one, text, sizeof text);
			const SIZE_T size = (length_of(name) + 1) * 2;
			WCHAR *copy = LocalAlloc(LMEM_FIXED, size);
			if (copy)
				to_wide(copy, (int)(size / 2), name);
			*(WCHAR **)out = copy;
			break;
		}
		case TI_GET_LENGTH: *(ULONG64 *)out = at.one->size; break;
		case TI_GET_TYPE:
		case TI_GET_TYPEID: *(DWORD *)out = at.one->type; break;
		case TI_GET_ADDRESS: *(ULONG64 *)out = at.in->base + at.one->rva; break;
		case TI_GET_ADDRESSOFFSET: *(DWORD *)out = at.one->rva; break;
		case TI_GET_SYMINDEX: *(DWORD *)out = at.one->index; break;
		default: done = set_error(ERROR_INVALID_FUNCTION);
		}
	unlock_symbols();
	return done;
}

static BOOL no_types(HANDLE process)
{
	lock_symbols();
	const BOOL known = session_of(process) != NULL;
	unlock_symbols();
	return known;
}

API(BOOL) SymEnumTypes(HANDLE process, ULONG64 base, PSYM_ENUMERATESYMBOLS_CALLBACK callback, PVOID context) { return no_types(process); }
API(BOOL) SymEnumTypesW(HANDLE process, ULONG64 base, PSYM_ENUMERATESYMBOLS_CALLBACKW callback, PVOID context) { return no_types(process); }
API(BOOL) SymEnumTypesByName(HANDLE process, ULONG64 base, PCSTR mask, PSYM_ENUMERATESYMBOLS_CALLBACK callback, PVOID context) { return no_types(process); }
API(BOOL) SymEnumTypesByNameW(HANDLE process, ULONG64 base, PCSTR mask, PSYM_ENUMERATESYMBOLS_CALLBACKW callback, PVOID context) { return no_types(process); }
API(BOOL) SymGetTypeFromName(HANDLE process, ULONG64 base, PCSTR name, PSYMBOL_INFO out) { return no_types(process) && set_error(ERROR_INVALID_PARAMETER); }
API(BOOL) SymGetTypeFromNameW(HANDLE process, ULONG64 base, PCWSTR name, PSYMBOL_INFOW out) { return no_types(process) && set_error(ERROR_INVALID_PARAMETER); }

static int by_address(const void *left, const void *right)
{
	const symbol *a = left, *b = right;
	return a->rva != b->rva ? a->rva < b->rva ? -1 : 1 : a->index < b->index ? -1 : a->index > b->index;
}

API(BOOL) SymAddSymbol(HANDLE process, ULONG64 base, PCSTR name, DWORD64 address, DWORD size, DWORD flags)
{
	lock_symbols();
	session *of = session_of(process);
	module *in = of ? module_at(of, base ? base : address) : NULL;
	symbol *made = NULL;
	if (in && address >= in->base && address - in->base < in->size) {
		load_symbols(of, in);
		if ((made = append(&in->symbols, sizeof *made))) {
			*made = (symbol){.rva = (DWORD)(address - in->base), .size = size, .flags = ADDED, .tag = TAG_CUSTOM, .index = ADDED_INDEX + of->added++,
				.name = keep_text(&in->memory, name, length_of(name))};
			sort_items(in->symbols.items, in->symbols.count, sizeof *made, by_address);
		}
	}
	unlock_symbols();
	return made ? TRUE : in ? set_error(ERROR_INVALID_ADDRESS) : FALSE;
}

API(BOOL) SymAddSymbolW(HANDLE process, ULONG64 base, PCWSTR name, DWORD64 address, DWORD size, DWORD flags)
{
	char narrow[1024];
	to_ansi(narrow, sizeof narrow, name);
	return SymAddSymbol(process, base, narrow, address, size, flags);
}

/* Only what the program added goes. */
API(BOOL) SymDeleteSymbol(HANDLE process, ULONG64 base, PCSTR name, DWORD64 address, DWORD flags)
{
	lock_symbols();
	session *of = session_of(process);
	module *in = of ? module_at(of, base ? base : address) : NULL;
	symbol *symbols = in ? in->symbols.items : NULL;
	BOOL done = FALSE;
	for (DWORD i = 0; in && i < in->symbols.count && !done; ++i)
		if (symbols[i].flags == ADDED && (name ? same_text(symbols[i].name, name, 1) : in->base + symbols[i].rva == address)) {
			memmove(symbols + i, symbols + i + 1, (in->symbols.count - i - 1) * sizeof *symbols);
			--in->symbols.count;
			done = TRUE;
		}
	unlock_symbols();
	return done ? TRUE : in ? set_error(ERROR_NOT_FOUND) : FALSE;
}

API(BOOL) SymDeleteSymbolW(HANDLE process, ULONG64 base, PCWSTR name, DWORD64 address, DWORD flags)
{
	char narrow[1024];
	if (name)
		to_ansi(narrow, sizeof narrow, name);
	return SymDeleteSymbol(process, base, name ? narrow : NULL, address, flags);
}

/* The function whose names are looked for when no module is told. */
API(BOOL) SymSetContext(HANDLE process, PIMAGEHLP_STACK_FRAME frame, PIMAGEHLP_CONTEXT context)
{
	found at = {0};
	lock_symbols();
	session *of = session_of(process);
	BOOL done = of && find_address(process, frame->InstructionOffset, &at);
	if (done && at.one->tag != TAG_FUNCTION)
		done = set_error(ERROR_NOT_SUPPORTED);
	if (done) {
		const DWORD64 scope = at.in->base + at.one->rva;
		if (of->scope == scope)
			done = set_error(ERROR_SUCCESS);
		of->scope = scope;
	}
	unlock_symbols();
	return done;
}

API(BOOL) SymSetScopeFromAddr(HANDLE process, ULONG64 address)
{
	IMAGEHLP_STACK_FRAME frame = {.InstructionOffset = address};
	return SymSetContext(process, &frame, NULL) || GetLastError() == ERROR_SUCCESS;
}

API(BOOL) SymSetScopeFromInlineContext(HANDLE process, ULONG64 address, ULONG context) { return SymSetScopeFromAddr(process, address); }

API(BOOL) SymSetScopeFromIndex(HANDLE process, ULONG64 base, DWORD index)
{
	found at;
	lock_symbols();
	const BOOL done = find_index(process, base, index, &at);
	const DWORD64 address = done ? at.in->base + at.one->rva : 0;
	unlock_symbols();
	return done && SymSetScopeFromAddr(process, address);
}

/* Source lines. The key of a line is its place in the module's list. */
static BOOL find_line(HANDLE process, DWORD64 address, module **in, const line **at)
{
	session *of = session_of(process);
	if (!of || !(*in = module_at(of, address)))
		return FALSE;
	load_symbols(of, *in);
	const line *lines = (*in)->lines.items;
	const DWORD rva = (DWORD)(address - (*in)->base);
	DWORD low = 0, high = (*in)->lines.count;
	while (low < high) {
		const DWORD middle = low + (high - low) / 2;
		if (lines[middle].rva <= rva)
			low = middle + 1;
		else
			high = middle;
	}
	while (low > 1 && lines[low - 2].rva == lines[low - 1].rva)
		--low;
	if (!low || !lines[low - 1].number)
		return set_error(ERROR_INVALID_ADDRESS);
	*at = &lines[low - 1];
	return TRUE;
}

static WCHAR *wide_file(module *in, const char *name)
{
	WCHAR text[1024];
	to_wide(text, ARRAYSIZE(text), name);
	WCHAR *copy = keep(&in->memory, ((size_t)lstrlenW(text) + 1) * 2);
	return copy ? lstrcpyW(copy, text) : L"";
}

typedef struct placed {
	const module *in;
	const line *at;
	WCHAR *wide;
} placed;

static BOOL step_line(HANDLE process, DWORD64 address, int by, module **in, const line **at)
{
	if (!find_line(process, address, in, at))
		return FALSE;
	const line *first = (*in)->lines.items, *next = *at + by;
	while (next >= first && next < first + (*in)->lines.count && (!next->number || next->rva == (*at)->rva))
		next += by;
	if (next < first || next >= first + (*in)->lines.count)
		return set_error(ERROR_NO_MORE_ITEMS);
	*at = next;
	return TRUE;
}

/* A line by the name of its file and its number, or the next that has code. */
static BOOL find_source(HANDLE process, const char *module_name, const char *file, DWORD number, module **in, const line **at)
{
	session *of = session_of(process);
	*at = NULL;
	for (module *one = of ? of->modules : NULL; one; one = one->next) {
		if (module_name && one != module_named(of, module_name, length_of(module_name)))
			continue;
		load_symbols(of, one);
		const line *lines = one->lines.items;
		for (DWORD i = 0; i < one->lines.count; ++i)
			if (lines[i].number >= number && lines[i].number && (!*at || lines[i].number < (*at)->number) && SymMatchFileName(lines[i].file, file, NULL, NULL)) {
				*at = &lines[i];
				*in = one;
			}
	}
	return *at ? TRUE : of ? set_error(ERROR_NOT_FOUND) : FALSE;
}

#define LINES(suffix, structure, address_type, name_of) \
	static BOOL fill_line##suffix(module *in, const line *at, structure *out) \
	{ \
		out->Key = (PVOID)(ULONG_PTR)(at - (const line *)in->lines.items + 1); \
		out->LineNumber = at->number; \
		out->FileName = name_of; \
		out->Address = (address_type)(in->base + at->rva); \
		return TRUE; \
	} \
	API(BOOL) SymGetLineFromAddr##suffix(HANDLE process, address_type address, PDWORD displacement, structure *out) \
	{ \
		module *in; \
		const line *at; \
		if (out->SizeOfStruct < sizeof *out) \
			return set_error(ERROR_INVALID_PARAMETER); \
		lock_symbols(); \
		const BOOL done = find_line(process, address, &in, &at) && fill_line##suffix(in, at, out); \
		if (done && displacement) \
			*displacement = (DWORD)(address - in->base - at->rva); \
		unlock_symbols(); \
		return done; \
	} \
	API(BOOL) SymGetLineNext##suffix(HANDLE process, structure *out) \
	{ \
		module *in; \
		const line *at; \
		lock_symbols(); \
		const BOOL done = step_line(process, out->Address, 1, &in, &at) && fill_line##suffix(in, at, out); \
		unlock_symbols(); \
		return done; \
	} \
	API(BOOL) SymGetLinePrev##suffix(HANDLE process, structure *out) \
	{ \
		module *in; \
		const line *at; \
		lock_symbols(); \
		const BOOL done = step_line(process, out->Address, -1, &in, &at) && fill_line##suffix(in, at, out); \
		unlock_symbols(); \
		return done; \
	}
LINES(64, IMAGEHLP_LINE64, DWORD64, (PCHAR)at->file)
LINES(W64, IMAGEHLP_LINEW64, DWORD64, wide_file(in, at->file))
LINES(, IMAGEHLP_LINE, DWORD, (PCHAR)at->file)

#define NAMED_LINES(suffix, structure) \
	API(BOOL) SymGetLineFromName##suffix(HANDLE process, PCSTR module_name, PCSTR file, DWORD number, PLONG displacement, structure *out) \
	{ \
		module *in; \
		const line *at; \
		lock_symbols(); \
		const BOOL done = find_source(process, module_name, file, number, &in, &at) && fill_line##suffix(in, at, out); \
		if (done && displacement) \
			*displacement = (LONG)(at->number - number); \
		unlock_symbols(); \
		return done; \
	}
NAMED_LINES(64, IMAGEHLP_LINE64)
NAMED_LINES(, IMAGEHLP_LINE)

API(BOOL) SymGetLineFromNameW64(HANDLE process, PCWSTR module_name, PCWSTR file, DWORD number, PLONG displacement, PIMAGEHLP_LINEW64 out)
{
	char narrow_module[256], narrow_file[MAX_PATH];
	module *in;
	const line *at;
	if (module_name)
		to_ansi(narrow_module, sizeof narrow_module, module_name);
	to_ansi(narrow_file, sizeof narrow_file, file);
	lock_symbols();
	const BOOL done = find_source(process, module_name ? narrow_module : NULL, narrow_file, number, &in, &at) && fill_lineW64(in, at, out);
	if (done && displacement)
		*displacement = (LONG)(at->number - number);
	unlock_symbols();
	return done;
}

API(BOOL) SymGetLineFromInlineContext(HANDLE process, DWORD64 address, ULONG context, DWORD64 base, PDWORD displacement, PIMAGEHLP_LINE64 out)
{
	return SymGetLineFromAddr64(process, address, displacement, out);
}

API(BOOL) SymGetLineFromInlineContextW(HANDLE process, DWORD64 address, ULONG context, DWORD64 base, PDWORD displacement, PIMAGEHLP_LINEW64 out)
{
	return SymGetLineFromAddrW64(process, address, displacement, out);
}

static module *sourced(HANDLE process, DWORD64 base, session **of)
{
	module *in = (*of = session_of(process)) ? module_at(*of, base) : NULL;
	if (in) {
		load_symbols(*of, in);
		if (in->type != SymPdb) {
			SetLastError(ERROR_NOT_SUPPORTED);
			return NULL;
		}
	}
	return in;
}

static BOOL visit_lines(HANDLE process, ULONG64 base, const char *file, DWORD number, void *callback, void *context, BOOL wide)
{
	session *of;
	BOOL wanted = TRUE;
	lock_symbols();
	module *in = sourced(process, base, &of);
	const line *lines = in ? in->lines.items : NULL;
	for (DWORD i = 0; in && i < in->lines.count && wanted; ++i) {
		if (!lines[i].number || (number && lines[i].number != number) || (file && *file && !SymMatchFileName(lines[i].file, file, NULL, NULL) && !match_text(lines[i].file, file, 0)))
			continue;
		if (wide) {
			SRCCODEINFOW about = {.SizeOfStruct = sizeof about, .Key = (PVOID)(ULONG_PTR)(i + 1), .ModBase = in->base, .LineNumber = lines[i].number,
				.Address = in->base + lines[i].rva};
			to_wide(about.FileName, ARRAYSIZE(about.FileName), lines[i].file);
			wanted = ((PSYM_ENUMLINES_CALLBACKW)callback)(&about, context);
		} else {
			SRCCODEINFO about = {.SizeOfStruct = sizeof about, .Key = (PVOID)(ULONG_PTR)(i + 1), .ModBase = in->base, .LineNumber = lines[i].number,
				.Address = in->base + lines[i].rva};
			copy_text(about.FileName, sizeof about.FileName, lines[i].file);
			wanted = ((PSYM_ENUMLINES_CALLBACK)callback)(&about, context);
		}
	}
	unlock_symbols();
	return in != NULL;
}

API(BOOL) SymEnumLines(HANDLE process, ULONG64 base, PCSTR object, PCSTR file, PSYM_ENUMLINES_CALLBACK callback, PVOID context)
{
	return visit_lines(process, base, file, 0, callback, context, FALSE);
}

API(BOOL) SymEnumLinesW(HANDLE process, ULONG64 base, PCWSTR object, PCSTR file, PSYM_ENUMLINES_CALLBACKW callback, PVOID context)
{
	char narrow[MAX_PATH];
	/* The header gives this name narrow letters, though they are wide. */
	if (file)
		to_ansi(narrow, sizeof narrow, (const WCHAR *)file);
	return visit_lines(process, base, file ? narrow : NULL, 0, callback, context, TRUE);
}

API(BOOL) SymEnumSourceLines(HANDLE process, ULONG64 base, PCSTR object, PCSTR file, DWORD number, DWORD flags, PSYM_ENUMLINES_CALLBACK callback, PVOID context)
{
	return visit_lines(process, base, file, number, callback, context, FALSE);
}

API(BOOL) SymEnumSourceLinesW(HANDLE process, ULONG64 base, PCWSTR object, PCWSTR file, DWORD number, DWORD flags, PSYM_ENUMLINES_CALLBACKW callback, PVOID context)
{
	char narrow[MAX_PATH];
	if (file)
		to_ansi(narrow, sizeof narrow, file);
	return visit_lines(process, base, file ? narrow : NULL, number, callback, context, TRUE);
}

static BOOL visit_files(HANDLE process, ULONG64 base, const char *mask, void *callback, void *context, BOOL wide)
{
	session *of;
	BOOL wanted = TRUE;
	lock_symbols();
	module *in = sourced(process, base, &of);
	for (DWORD i = 0; in && i < in->files.count && wanted; ++i) {
		const char *name = ((const char **)in->files.items)[i];
		if (mask && *mask && !match_text(name, mask, 0))
			continue;
		if (wide)
			wanted = ((PSYM_ENUMSOURCEFILES_CALLBACKW)callback)(&(SOURCEFILEW){in->base, wide_file(in, name)}, context);
		else
			wanted = ((PSYM_ENUMSOURCEFILES_CALLBACK)callback)(&(SOURCEFILE){in->base, (PCHAR)name}, context);
	}
	unlock_symbols();
	return in != NULL;
}

API(BOOL) SymEnumSourceFiles(HANDLE process, ULONG64 base, PCSTR mask, PSYM_ENUMSOURCEFILES_CALLBACK callback, PVOID context)
{
	return visit_files(process, base, mask, callback, context, FALSE);
}

API(BOOL) SymEnumSourceFilesW(HANDLE process, ULONG64 base, PCWSTR mask, PSYM_ENUMSOURCEFILES_CALLBACKW callback, PVOID context)
{
	char narrow[MAX_PATH];
	if (mask)
		to_ansi(narrow, sizeof narrow, mask);
	return visit_files(process, base, mask ? narrow : NULL, callback, context, TRUE);
}

/* No source is kept in the program databases or fetched from a server. */
API(BOOL) SymGetSourceFileToken(HANDLE process, ULONG64 base, PCSTR file, PVOID *token, DWORD *size) { return set_error(ERROR_FILE_NOT_FOUND); }
API(BOOL) SymGetSourceFileTokenW(HANDLE process, ULONG64 base, PCWSTR file, PVOID *token, DWORD *size) { return set_error(ERROR_FILE_NOT_FOUND); }
API(BOOL) SymGetSourceFile(HANDLE process, ULONG64 base, PCSTR parameters, PCSTR file, PSTR path, DWORD size) { return set_error(ERROR_FILE_NOT_FOUND); }
API(BOOL) SymGetSourceFileW(HANDLE process, ULONG64 base, PCWSTR parameters, PCWSTR file, PWSTR path, DWORD size) { return set_error(ERROR_FILE_NOT_FOUND); }
