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

/* memory.c */
void *grab(SIZE_T size);
void release(void *pointer);
void *append(table *list, size_t size);
void *keep(block **memory, size_t size);
char *keep_text(block **memory, const char *text, size_t length);
void drop_blocks(block **memory);
BOOL set_error(DWORD error);
size_t length_of(const char *text);
int same_text(const char *left, const char *right, int sensitive);
size_t copy_text(char *to, size_t room, const char *from);
void copy_wide(WCHAR *to, size_t room, const WCHAR *from);
void to_wide(WCHAR *to, int room, const char *from);
void to_ansi(char *to, int room, const WCHAR *from);
WCHAR *wide_copy(const char *text);
const WCHAR *file_part(const WCHAR *path);
BYTE *map_file(const WCHAR *path, HANDLE file, DWORD *size);
void sort_items(void *items, size_t count, size_t size, int (*compare)(const void *, const void *));

/* image.c */
BOOL image_open(image *from);
BOOL image_read(const image *from, DWORD rva, void *out, DWORD size);
BOOL image_text(const image *from, DWORD rva, char *out, DWORD size);

/* module.c */
session *session_of(HANDLE process);
void lock_symbols(void);
void unlock_symbols(void);
module *module_at(session *of, DWORD64 address);
module *module_named(session *of, const char *name, size_t length);
void load_symbols(session *of, module *one);

/* pdb.c */
BOOL load_pdb(module *one, const WCHAR *path);
BOOL pdb_identity(const BYTE *view, DWORD size, GUID *guid, DWORD *signature, DWORD *age);

/* files.c */
BOOL find_pdb(const session *of, const module *one, WCHAR *found);

/* query.c */
BOOL match_text(const char *text, const char *mask, int sensitive);
