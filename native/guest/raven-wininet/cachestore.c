/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "cache.h"
#include <shlobj.h>

/* The cache of the Internet: files in a folder of the user, and an index of the addresses they came from. The index is read again when
 * another process changed it, and written whole; the counts of programs that have a file in use stay in this process. */

#define INDEX_MAGIC 0x31434952u

static SRWLOCK lock = SRWLOCK_INIT;
static HANDLE shared;
static struct cache_entry *entries;
static struct cache_group *groups;
static FILETIME read_at;

BOOL cache_folder(WCHAR *folder)
{
	if (FAILED(SHGetFolderPathW(NULL, CSIDL_INTERNET_CACHE | CSIDL_FLAG_CREATE, NULL, 0, folder)))
		return FALSE;
	SHCreateDirectoryExW(NULL, folder, NULL);
	return TRUE;
}

static BOOL index_file(WCHAR *file)
{
	if (!cache_folder(file))
		return FALSE;
	lstrcatW(file, L"\\index.rvn");
	return TRUE;
}

static void drop_entry(struct cache_entry *entry)
{
	give_back(entry->url);
	give_back(entry->file);
	give_back(entry->head);
	give_back(entry->extension);
	give_back(entry);
}

struct cache_entry *first_entry(void) { return entries; }
struct cache_group **first_group(void) { return &groups; }

struct cache_entry *find_entry(const WCHAR *url)
{
	for (struct cache_entry *entry = entries; entry; entry = entry->next)
		if (!entry->doomed && !lstrcmpW(entry->url, url))
			return entry;
	return NULL;
}

struct cache_entry *add_entry(const WCHAR *url)
{
	struct cache_entry *entry = find_entry(url);
	if (entry)
		return entry;
	entry = take(sizeof *entry);
	if (!entry)
		return NULL;
	entry->url = copy_text(url);
	entry->next = entries;
	entries = entry;
	return entry;
}

/* Takes an entry out with its file, when that is one the cache made. */
void remove_entry(struct cache_entry *entry)
{
	WCHAR folder[MAX_PATH];
	for (struct cache_entry **at = &entries; *at; at = &(*at)->next)
		if (*at == entry) {
			*at = entry->next;
			break;
		}
	if (entry->file && cache_folder(folder) && starts_with(entry->file, folder))
		DeleteFileW(entry->file);
	drop_entry(entry);
}

/* ---- the file of the index ---- */

struct reader {
	const BYTE *at, *end;
	BOOL failed;
};
