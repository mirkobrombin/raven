/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#pragma once

#define WIN32_LEAN_AND_MEAN
#include <stddef.h>
#include <windows.h>
#include <winternl.h>
/* What the headers import from here is defined here. */
#undef DECLSPEC_IMPORT
#define DECLSPEC_IMPORT
#define _IMAGEHLP_SOURCE_
/* Without the names dbghelp.h gives 32-bit forms in 64-bit programs: both are defined here. */
#include <psdk_inc/_dbg_LOAD_IMAGE.h>
#include <psdk_inc/_dbg_common.h>

#ifdef _WIN64
typedef void *PIMAGE_DEBUG_INFORMATION;
#endif

#define API(type) __declspec(dllexport) type WINAPI

/* SymTagEnum of the debug interface. */
enum { TAG_FUNCTION = 5, TAG_DATA = 7, TAG_PUBLIC = 10, TAG_CUSTOM = 26 };

typedef struct symbol {
	DWORD rva, size, flags, tag, type, index;
	/* The letters the compiler put before the name of a public symbol. */
	DWORD lead;
	const char *name;
} symbol;

/* A line of source; the entry that ends a run of code has the number 0. */
typedef struct line {
	DWORD rva, number;
	const char *file;
} line;

typedef struct table {
	void *items;
	DWORD count, room;
} table;

typedef struct block {
	struct block *next;
	size_t used, size;
} block;

typedef struct module {
	struct module *next;
	DWORD64 base;
	DWORD size, stamp, checksum, machine;
	WCHAR image[MAX_PATH], pdb[MAX_PATH], name[64], given_name[64];
	char code_view[MAX_PATH];
	GUID guid;
	DWORD signature, age;
	BOOL loaded, virtual, unmatched;
	SYM_TYPE type;
	/* Both in the order of their addresses. */
	table symbols, lines, files;
	block *memory;
} module;

typedef struct session {
	struct session *next;
	HANDLE process;
	module *modules;
	WCHAR *path;
	PSYMBOL_FUNCENTRY_CALLBACK64 entries;
	PSYMBOL_FUNCENTRY_CALLBACK entries32;
	ULONG64 entries_context;
	PSYMBOL_REGISTERED_CALLBACK64 callback;
	ULONG64 callback_context;
	DWORD64 scope;
	DWORD added;
} session;

/* The parts of an image, read from the process it is loaded in or from its file. */
typedef struct image {
	HANDLE process;
	DWORD64 base;
	const BYTE *view;
	DWORD view_size;
	WORD machine, section_count;
	DWORD sections, stamp, checksum, size;
	DWORD64 preferred;
	IMAGE_DATA_DIRECTORY directories[16];
} image;

extern DWORD symbol_options;
