/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#ifndef RAVEN_WININET_CACHE_H
#define RAVEN_WININET_CACHE_H

#include "internet.h"

#define ENTRY_GROUPS 4

struct cache_group {
	struct cache_group *next;
	GROUPID id;
	INTERNET_CACHE_GROUP_INFOW about;
};

struct cache_entry {
	struct cache_entry *next;
	WCHAR *url, *file, *head, *extension;
	DWORD type, hits, exempt, uses;
	/* Deleted while a program had its file: it goes when that ends. */
	BOOL doomed;
	ULONGLONG size;
	FILETIME modified, expires, accessed, synced;
	GROUPID groups[ENTRY_GROUPS];
};

/* The index of the cache, which the processes share: everything about it happens between these two, the second of which writes it when it
 * changed. */
void open_index(void);
void close_index(BOOL changed);
struct cache_entry *find_entry(const WCHAR *url);
struct cache_entry *add_entry(const WCHAR *url);
void remove_entry(struct cache_entry *entry);
struct cache_entry *first_entry(void);
struct cache_group **first_group(void);

#endif
