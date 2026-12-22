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

static void read_bytes(struct reader *from, void *out, DWORD size)
{
	if ((SIZE_T)(from->end - from->at) < size) {
		from->failed = TRUE;
		memset(out, 0, size);
		return;
	}
	memcpy(out, from->at, size);
	from->at += size;
}

static WCHAR *read_string(struct reader *from)
{
	DWORD length;
	WCHAR *text;
	read_bytes(from, &length, sizeof length);
	if (length == (DWORD)-1 || from->failed)
		return NULL;
	if (length > (SIZE_T)(from->end - from->at) / sizeof(WCHAR)) {
		from->failed = TRUE;
		return NULL;
	}
	text = copy_part((const WCHAR *)from->at, length);
	from->at += length * sizeof(WCHAR);
	return text;
}

static void write_string(struct bytes *to, const WCHAR *text)
{
	const DWORD length = text ? (DWORD)lstrlenW(text) : (DWORD)-1;
	add_bytes(to, &length, sizeof length);
	if (text)
		add_bytes(to, text, length * sizeof(WCHAR));
}

/* The numbers of an entry follow each other in the structure, from its type to its groups. */
#define NUMBERS_START offsetof(struct cache_entry, size)
#define NUMBERS_SIZE (sizeof(struct cache_entry) - NUMBERS_START)

static void load(void)
{
	WCHAR file[MAX_PATH + 16];
	WIN32_FILE_ATTRIBUTE_DATA data;
	struct cache_entry *before = entries;
	struct reader from = {0};
	DWORD got = 0, magic = 0, count = 0;
	BYTE *bytes;
	HANDLE handle;
	if (!index_file(file) || !GetFileAttributesExW(file, GetFileExInfoStandard, &data) || !CompareFileTime(&data.ftLastWriteTime, &read_at))
		return;
	handle = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
	if (handle == INVALID_HANDLE_VALUE)
		return;
	bytes = take(data.nFileSizeLow + 1);
	if (bytes)
		ReadFile(handle, bytes, data.nFileSizeLow, &got, NULL);
	CloseHandle(handle);
	read_at = data.ftLastWriteTime;
	from.at = bytes;
	from.end = bytes + got;
	read_bytes(&from, &magic, sizeof magic);
	if (magic != INDEX_MAGIC) {
		give_back(bytes);
		return;
	}
	while (groups) {
		struct cache_group *const next = groups->next;
		give_back(groups);
		groups = next;
	}
	read_bytes(&from, &count, sizeof count);
	while (count-- && !from.failed) {
		struct cache_group *group = take(sizeof *group);
		if (!group)
			break;
		read_bytes(&from, &group->id, sizeof group->id);
		read_bytes(&from, &group->about, sizeof group->about);
		group->next = groups;
		groups = group;
	}
	entries = NULL;
	read_bytes(&from, &count, sizeof count);
	while (count-- && !from.failed) {
		struct cache_entry *entry = take(sizeof *entry);
		if (!entry)
			break;
		entry->url = read_string(&from);
		entry->file = read_string(&from);
		entry->head = read_string(&from);
		entry->extension = read_string(&from);
		read_bytes(&from, &entry->type, sizeof entry->type);
		read_bytes(&from, &entry->hits, sizeof entry->hits);
		read_bytes(&from, &entry->exempt, sizeof entry->exempt);
		read_bytes(&from, (BYTE *)entry + NUMBERS_START, NUMBERS_SIZE);
		if (from.failed || !entry->url) {
			drop_entry(entry);
			break;
		}
		for (const struct cache_entry *old = before; old; old = old->next)
			if (old->uses && !lstrcmpW(old->url, entry->url))
				entry->uses = old->uses;
		entry->next = entries;
		entries = entry;
	}
	while (before) {
		struct cache_entry *const next = before->next;
		drop_entry(before);
		before = next;
	}
	give_back(bytes);
}

static void save(void)
{
	WCHAR file[MAX_PATH + 16];
	WIN32_FILE_ATTRIBUTE_DATA data;
	struct bytes to = {0};
	const DWORD magic = INDEX_MAGIC;
	DWORD count = 0, put;
	HANDLE handle;
	if (!index_file(file))
		return;
	add_bytes(&to, &magic, sizeof magic);
	for (const struct cache_group *group = groups; group; group = group->next)
		++count;
	add_bytes(&to, &count, sizeof count);
	for (const struct cache_group *group = groups; group; group = group->next) {
		add_bytes(&to, &group->id, sizeof group->id);
		add_bytes(&to, &group->about, sizeof group->about);
	}
	count = 0;
	for (const struct cache_entry *entry = entries; entry; entry = entry->next)
		count += !entry->doomed;
	add_bytes(&to, &count, sizeof count);
	for (const struct cache_entry *entry = entries; entry; entry = entry->next) {
		if (entry->doomed)
			continue;
		write_string(&to, entry->url);
		write_string(&to, entry->file);
		write_string(&to, entry->head);
		write_string(&to, entry->extension);
		add_bytes(&to, &entry->type, sizeof entry->type);
		add_bytes(&to, &entry->hits, sizeof entry->hits);
		add_bytes(&to, &entry->exempt, sizeof entry->exempt);
		add_bytes(&to, (const BYTE *)entry + NUMBERS_START, NUMBERS_SIZE);
	}
	handle = CreateFileW(file, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (handle != INVALID_HANDLE_VALUE) {
		WriteFile(handle, to.data + to.start, (DWORD)to.length, &put, NULL);
		CloseHandle(handle);
		if (GetFileAttributesExW(file, GetFileExInfoStandard, &data))
			read_at = data.ftLastWriteTime;
	}
	clear_bytes(&to);
}

void open_index(void)
{
	AcquireSRWLockExclusive(&lock);
	if (!shared)
		shared = CreateMutexW(NULL, FALSE, L"Local\\RavenInternetCache");
	if (shared)
		WaitForSingleObject(shared, 5000);
	load();
}

void close_index(BOOL changed)
{
	const DWORD error = GetLastError();
	if (changed)
		save();
	if (shared)
		ReleaseMutex(shared);
	ReleaseSRWLockExclusive(&lock);
	SetLastError(error);
}

/* ---- new files ---- */

static BOOL plain(WCHAR character)
{
	return (character >= L'0' && character <= L'9') || (character >= L'a' && character <= L'z') || (character >= L'A' && character <= L'Z') ||
		character == L'-' || character == L'_';
}

/* Makes an empty file for an address, named after the end of its path: name[1].ext in a folder of the cache. */
BOOL new_cache_file(const WCHAR *url, const WCHAR *extension, WCHAR *file)
{
	WCHAR folder[MAX_PATH], name[48], shown[16];
	const WCHAR *start = url, *end;
	DWORD hash = 2166136261u, length = 0;
	for (const WCHAR *at = url; *at; ++at)
		hash = (hash ^ *at) * 16777619u;
	for (end = url; *end && *end != L'?' && *end != L'#'; ++end)
		if (*end == L'/' || *end == L':')
			start = end + 1;
	for (; start < end && *start != L'.' && length < 40; ++start)
		if (plain(*start))
			name[length++] = *start;
	if (!length)
		name[length++] = L'x';
	name[length] = 0;
	for (length = 0; extension && *extension && length < ARRAYSIZE(shown) - 1; ++extension)
		if (plain(*extension))
			shown[length++] = *extension;
	shown[length] = 0;
	if (!cache_folder(folder))
		return FALSE;
	/* Kept within what a path may be, for a user with a long name. */
	if (lstrlenW(folder) + 9 + lstrlenW(name) + 24 + lstrlenW(shown) >= MAX_PATH)
		return fail(ERROR_FILENAME_EXCED_RANGE);
	wsprintfW(folder + lstrlenW(folder), L"\\%08X", hash & 0xf);
	CreateDirectoryW(folder, NULL);
	for (DWORD number = 1; number < 100000; ++number) {
		HANDLE handle;
		wsprintfW(file, shown[0] ? L"%s\\%s[%u].%s" : L"%s\\%s[%u]", folder, name, number, shown);
		handle = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
		if (handle != INVALID_HANDLE_VALUE) {
			CloseHandle(handle);
			return TRUE;
		}
		if (GetLastError() != ERROR_FILE_EXISTS)
			return FALSE;
	}
	return fail(ERROR_FILE_EXISTS);
}
