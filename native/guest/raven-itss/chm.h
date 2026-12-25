/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven itss component: compiled help files (.chm) as storages, and the protocols that serve their pages: ms-its:book.chm::/page.htm. */
#ifndef RAVEN_ITSS_CHM_H
#define RAVEN_ITSS_CHM_H

#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <urlmon.h>
#include <shlwapi.h>

#ifndef CONTAINING_RECORD
#define CONTAINING_RECORD(address, type, field) ((type *)((char *)(address) - offsetof(type, field)))
#endif

extern LONG objects;

void *allocate(size_t size);
void release_memory(void *block);

/* chm.c: one entry of a file's directory. */
typedef struct {
	/* As the file has it, with its first slash: /pages/start.htm; a directory ends with one. */
	WCHAR *name;
	int section;
	ULONGLONG offset, size;
} entry;

typedef struct chm chm;

/* Opens a compiled help file, or one that lies in bytes of the caller. */
HRESULT chm_open(const WCHAR *path, ILockBytes *bytes, chm **out);
void chm_add(chm *self);
void chm_drop(chm *self);
/* The entry of this name without regard to case, or NULL. */
const entry *chm_find(chm *self, const WCHAR *name);
/* The entries whose names begin so follow one another from the place given back to the end of the list. */
int chm_first(chm *self, const WCHAR *prefix);
const entry *chm_entry(chm *self, int index);
HRESULT chm_read(chm *self, const entry *from, ULONGLONG offset, void *out, ULONG size, ULONG *got);
const FILETIME *chm_time(const chm *self);
BOOL chm_is_one(const WCHAR *path, ILockBytes *bytes);

/* storage.c */
HRESULT storage_create(chm *file, const WCHAR *directory, IStorage **out);
HRESULT stream_create(chm *file, const entry *from, IStream **out);

/* library.c, name.c and protocol.c */
HRESULT create_library(IUnknown *outer, REFIID riid, void **out);
HRESULT create_parser(IUnknown *outer, REFIID riid, void **out);
HRESULT create_protocol(IUnknown *outer, REFIID riid, void **out);
/* Opens the file an address names and finds its page. */
HRESULT find_page(const WCHAR *address, chm **file, const entry **page);

#endif
