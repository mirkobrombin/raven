/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "cache.h"

/* The functions for the cache's entries. The two forms of the entry structure differ only in what their pointers point at. */

static DWORD text_size(const WCHAR *text, BOOL wide)
{
	return !text ? 0 : wide ? (lstrlenW(text) + 1) * sizeof(WCHAR) : (DWORD)WideCharToMultiByte(CP_ACP, 0, text, -1, NULL, 0, NULL, NULL);
}

static void *put_text(BYTE **at, const WCHAR *text, BOOL wide)
{
	void *const start = *at;
	const DWORD size = text_size(text, wide);
	if (!size)
		return NULL;
	if (wide)
		memcpy(start, text, size);
	else
		WideCharToMultiByte(CP_ACP, 0, text, -1, start, size, NULL, NULL);
	*at += size;
	return start;
}

/* Fills the structure with its texts behind it, or says how much room that takes. */
static BOOL give_entry(const struct cache_entry *entry, void *buffer, DWORD *size, BOOL wide)
{
	INTERNET_CACHE_ENTRY_INFOW *out = buffer;
	const DWORD needed = sizeof *out + text_size(entry->url, wide) + text_size(entry->file, wide) + text_size(entry->head, wide) +
		text_size(entry->extension, wide);
	BYTE *at;
	if (!size)
		return fail(ERROR_INVALID_PARAMETER);
	if (!out || *size < needed) {
		*size = needed;
		return fail(ERROR_INSUFFICIENT_BUFFER);
	}
	*size = needed;
	at = (BYTE *)(out + 1);
	memset(out, 0, sizeof *out);
	out->dwStructSize = sizeof *out;
	out->lpszSourceUrlName = put_text(&at, entry->url, wide);
	out->lpszLocalFileName = put_text(&at, entry->file, wide);
	out->lpHeaderInfo = put_text(&at, entry->head, wide);
	out->dwHeaderInfoSize = out->lpHeaderInfo ? (wide ? (DWORD)lstrlenW(entry->head) : text_size(entry->head, FALSE) - 1) : 0;
	out->lpszFileExtension = put_text(&at, entry->extension, wide);
	out->CacheEntryType = entry->type;
	out->dwUseCount = entry->uses;
	out->dwHitRate = entry->hits;
	out->dwSizeLow = (DWORD)entry->size;
	out->dwSizeHigh = (DWORD)(entry->size >> 32);
	out->LastModifiedTime = entry->modified;
	out->ExpireTime = entry->expires;
	out->LastAccessTime = entry->accessed;
	out->LastSyncTime = entry->synced;
	out->dwExemptDelta = entry->exempt;
	return TRUE;
}

/* ---- making entries ---- */

BOOL WINAPI CreateUrlCacheEntryW(LPCWSTR url, DWORD expected, LPCWSTR extension, LPWSTR file, DWORD reserved)
{
	if (!url || !url[0] || !file)
		return fail(ERROR_INVALID_PARAMETER);
	return new_cache_file(url, extension, file);
}

BOOL WINAPI CreateUrlCacheEntryA(LPCSTR url, DWORD expected, LPCSTR extension, LPSTR file, DWORD reserved)
{
	WCHAR *wide_url = widen(url), *wide_extension = widen(extension), wide_file[MAX_PATH];
	BOOL made = file && CreateUrlCacheEntryW(wide_url, expected, wide_extension, wide_file, reserved);
	if (made)
		made = WideCharToMultiByte(CP_ACP, 0, wide_file, -1, file, MAX_PATH, NULL, NULL) != 0;
	give_back(wide_url);
	give_back(wide_extension);
	return made;
}

BOOL WINAPI CommitUrlCacheEntryW(LPCWSTR url, LPCWSTR file, FILETIME expires, FILETIME modified, DWORD type, LPWSTR head, DWORD length, LPCWSTR extension,
	LPCWSTR original)
{
	WIN32_FILE_ATTRIBUTE_DATA data = {0};
	struct cache_entry *entry;
	BOOL done = TRUE;
	if (!url || !url[0])
		return fail(ERROR_INVALID_PARAMETER);
	if (file && !GetFileAttributesExW(file, GetFileExInfoStandard, &data))
		return FALSE;
	open_index();
	entry = add_entry(url);
	if (!entry) {
		done = fail(ERROR_NOT_ENOUGH_MEMORY);
	} else if (entry->uses && entry->file && file && lstrcmpiW(entry->file, file)) {
		done = fail(ERROR_SHARING_VIOLATION);
	} else {
		if (entry->file && (!file || lstrcmpiW(entry->file, file)))
			DeleteFileW(entry->file);
		give_back(entry->file);
		give_back(entry->head);
		give_back(entry->extension);
		entry->file = copy_text(file);
		entry->head = head ? copy_part(head, length ? length : (DWORD)lstrlenW(head)) : NULL;
		entry->extension = copy_text(extension);
		entry->type = type | (starts_with(url, L"cookie:") ? COOKIE_CACHE_ENTRY : starts_with(url, L"visited:") ? URLHISTORY_CACHE_ENTRY : 0);
		if (!(entry->type & (NORMAL_CACHE_ENTRY | STICKY_CACHE_ENTRY)))
			entry->type |= NORMAL_CACHE_ENTRY;
		entry->size = (ULONGLONG)data.nFileSizeHigh << 32 | data.nFileSizeLow;
		entry->modified = modified;
		entry->expires = expires;
		++entry->hits;
		GetSystemTimeAsFileTime(&entry->accessed);
		entry->synced = entry->accessed;
	}
	close_index(done);
	return done;
}

BOOL WINAPI CommitUrlCacheEntryA(LPCSTR url, LPCSTR file, FILETIME expires, FILETIME modified, DWORD type, LPBYTE head, DWORD length, LPCSTR extension,
	LPCSTR original)
{
	WCHAR *wide_url = widen(url), *wide_file = widen(file), *wide_extension = widen(extension);
	WCHAR *wide_head = head ? widen_part((const char *)head, length ? length : (DWORD)-1) : NULL;
	const BOOL done = CommitUrlCacheEntryW(wide_url, wide_file, expires, modified, type, wide_head, 0, wide_extension, NULL);
	const DWORD error = GetLastError();
	give_back(wide_url);
	give_back(wide_file);
	give_back(wide_extension);
	give_back(wide_head);
	SetLastError(error);
	return done;
}

/* ---- asking for entries ---- */

static BOOL get_entry(const WCHAR *url, void *buffer, DWORD *size, BOOL use, BOOL wide)
{
	struct cache_entry *entry;
	BOOL done;
	if (!url)
		return fail(ERROR_INVALID_PARAMETER);
	open_index();
	entry = find_entry(url);
	if (!entry || (use && !entry->file))
		done = fail(entry ? ERROR_INVALID_DATA : ERROR_FILE_NOT_FOUND);
	else if (use && GetFileAttributesW(entry->file) == INVALID_FILE_ATTRIBUTES)
		done = fail(ERROR_FILE_NOT_FOUND);
	else if (size || use)
		done = give_entry(entry, buffer, size, wide);
	else
		done = TRUE;
	if (done && use) {
		++entry->uses;
		++entry->hits;
		GetSystemTimeAsFileTime(&entry->accessed);
	}
	close_index(done && use);
	return done;
}

BOOL WINAPI GetUrlCacheEntryInfoW(LPCWSTR url, INTERNET_CACHE_ENTRY_INFOW *entry, DWORD *size) { return get_entry(url, entry, size, FALSE, TRUE); }

BOOL WINAPI GetUrlCacheEntryInfoA(LPCSTR url, INTERNET_CACHE_ENTRY_INFOA *entry, DWORD *size)
{
	WCHAR *wide = widen(url);
	const BOOL done = get_entry(wide, entry, size, FALSE, FALSE);
	give_back(wide);
	return done;
}

BOOL WINAPI GetUrlCacheEntryInfoExW(LPCWSTR url, INTERNET_CACHE_ENTRY_INFOW *entry, DWORD *size, LPWSTR redirect, DWORD *redirect_size, LPVOID reserved,
	DWORD flags)
{
	if (redirect || redirect_size || reserved)
		return fail(ERROR_INVALID_PARAMETER);
	return get_entry(url, entry, size, FALSE, TRUE);
}

BOOL WINAPI GetUrlCacheEntryInfoExA(LPCSTR url, INTERNET_CACHE_ENTRY_INFOA *entry, DWORD *size, LPSTR redirect, DWORD *redirect_size, LPVOID reserved,
	DWORD flags)
{
	if (redirect || redirect_size || reserved)
		return fail(ERROR_INVALID_PARAMETER);
	return GetUrlCacheEntryInfoA(url, entry, size);
}

BOOL WINAPI SetUrlCacheEntryInfoW(LPCWSTR url, INTERNET_CACHE_ENTRY_INFOW *in, DWORD fields)
{
	struct cache_entry *entry;
	if (!url || !in || in->dwStructSize != sizeof *in)
		return fail(ERROR_INVALID_PARAMETER);
	open_index();
	entry = find_entry(url);
	if (entry) {
		if (fields & CACHE_ENTRY_ATTRIBUTE_FC)
			entry->type = in->CacheEntryType;
		if (fields & CACHE_ENTRY_HITRATE_FC)
			entry->hits = in->dwHitRate;
		if (fields & CACHE_ENTRY_MODTIME_FC)
			entry->modified = in->LastModifiedTime;
		if (fields & CACHE_ENTRY_EXPTIME_FC)
			entry->expires = in->ExpireTime;
		if (fields & CACHE_ENTRY_ACCTIME_FC)
			entry->accessed = in->LastAccessTime;
		if (fields & CACHE_ENTRY_SYNCTIME_FC)
			entry->synced = in->LastSyncTime;
		if (fields & CACHE_ENTRY_EXEMPT_DELTA_FC)
			entry->exempt = in->dwExemptDelta;
	}
	close_index(entry != NULL);
	return entry ? TRUE : fail(ERROR_FILE_NOT_FOUND);
}

BOOL WINAPI SetUrlCacheEntryInfoA(LPCSTR url, INTERNET_CACHE_ENTRY_INFOA *in, DWORD fields)
{
	WCHAR *wide = widen(url);
	const BOOL done = SetUrlCacheEntryInfoW(wide, (INTERNET_CACHE_ENTRY_INFOW *)in, fields);
	give_back(wide);
	return done;
}

BOOL WINAPI IsUrlCacheEntryExpiredW(LPCWSTR url, DWORD flags, FILETIME *modified)
{
	const struct cache_entry *entry;
	BOOL expired = TRUE;
	FILETIME now;
	if (!url || !modified)
		return TRUE;
	memset(modified, 0, sizeof *modified);
	GetSystemTimeAsFileTime(&now);
	open_index();
	entry = find_entry(url);
	if (entry) {
		*modified = entry->modified;
		expired = (entry->expires.dwLowDateTime || entry->expires.dwHighDateTime) && CompareFileTime(&entry->expires, &now) <= 0;
	}
	close_index(FALSE);
	return expired;
}

BOOL WINAPI IsUrlCacheEntryExpiredA(LPCSTR url, DWORD flags, FILETIME *modified)
{
	WCHAR *wide = widen(url);
	const BOOL expired = IsUrlCacheEntryExpiredW(wide, flags, modified);
	give_back(wide);
	return expired;
}

/* ---- files in use ---- */

BOOL WINAPI RetrieveUrlCacheEntryFileW(LPCWSTR url, INTERNET_CACHE_ENTRY_INFOW *entry, DWORD *size, DWORD reserved)
{
	return size ? get_entry(url, entry, size, TRUE, TRUE) : fail(ERROR_INVALID_PARAMETER);
}

BOOL WINAPI RetrieveUrlCacheEntryFileA(LPCSTR url, INTERNET_CACHE_ENTRY_INFOA *entry, DWORD *size, DWORD reserved)
{
	WCHAR *wide = widen(url);
	const BOOL done = size ? get_entry(wide, entry, size, TRUE, FALSE) : fail(ERROR_INVALID_PARAMETER);
	give_back(wide);
	return done;
}

BOOL WINAPI UnlockUrlCacheEntryFileW(LPCWSTR url, DWORD reserved)
{
	struct cache_entry *found = NULL;
	BOOL removed = FALSE;
	if (!url)
		return fail(ERROR_INVALID_PARAMETER);
	open_index();
	for (struct cache_entry *entry = first_entry(); entry && !found; entry = entry->next)
		if (entry->uses && !lstrcmpW(entry->url, url))
			found = entry;
	if (found && !--found->uses && found->doomed) {
		remove_entry(found);
		removed = TRUE;
	}
	close_index(removed);
	return found ? TRUE : fail(ERROR_FILE_NOT_FOUND);
}

BOOL WINAPI UnlockUrlCacheEntryFileA(LPCSTR url, DWORD reserved)
{
	WCHAR *wide = widen(url);
	const BOOL done = UnlockUrlCacheEntryFileW(wide, reserved);
	give_back(wide);
	return done;
}

#undef UnlockUrlCacheEntryFile
BOOL WINAPI UnlockUrlCacheEntryFile(LPCSTR url, DWORD reserved) { return UnlockUrlCacheEntryFileA(url, reserved); }

BOOL WINAPI DeleteUrlCacheEntryW(LPCWSTR url)
{
	struct cache_entry *entry;
	BOOL done;
	if (!url)
		return fail(ERROR_INVALID_PARAMETER);
	open_index();
	entry = find_entry(url);
	if (!entry) {
		done = fail(ERROR_FILE_NOT_FOUND);
	} else if (entry->uses) {
		entry->doomed = TRUE;
		done = fail(ERROR_SHARING_VIOLATION);
	} else {
		remove_entry(entry);
		done = TRUE;
	}
	close_index(entry != NULL);
	return done;
}

BOOL WINAPI DeleteUrlCacheEntryA(LPCSTR url)
{
	WCHAR *wide = widen(url);
	const BOOL done = DeleteUrlCacheEntryW(wide);
	give_back(wide);
	return done;
}

BOOL WINAPI DeleteUrlCacheEntry(LPCSTR url) { return DeleteUrlCacheEntryA(url); }

/* Makes room by letting go of what no program has in use and none has asked to keep. */
BOOL WINAPI FreeUrlCacheSpaceW(LPCWSTR path, DWORD percent, DWORD filter)
{
	open_index();
	for (struct cache_entry *entry = first_entry(), *next; entry; entry = next) {
		next = entry->next;
		if (!entry->uses && !(entry->type & (STICKY_CACHE_ENTRY | COOKIE_CACHE_ENTRY | URLHISTORY_CACHE_ENTRY)) && (!filter || !(entry->type & filter)))
			remove_entry(entry);
	}
	close_index(TRUE);
	return TRUE;
}

BOOL WINAPI FreeUrlCacheSpaceA(LPCSTR path, DWORD percent, DWORD filter) { return FreeUrlCacheSpaceW(NULL, percent, filter); }

/* ---- streams ---- */

#define STREAM_MAGIC 0x6d727473u

struct stream {
	DWORD magic;
	HANDLE file;
	WCHAR *url;
};

static HANDLE open_stream(WCHAR *url, void *entry, DWORD *size, BOOL wide)
{
	const INTERNET_CACHE_ENTRY_INFOW *const info = entry;
	struct stream *stream;
	HANDLE file;
	if (!size || !url || !get_entry(url, entry, size, TRUE, wide)) {
		if (!size || !url)
			SetLastError(ERROR_INVALID_PARAMETER);
		give_back(url);
		return NULL;
	}
	file = wide ? CreateFileW(info->lpszLocalFileName, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL) :
		CreateFileA((const char *)info->lpszLocalFileName, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	stream = file == INVALID_HANDLE_VALUE ? NULL : take(sizeof *stream);
	if (!stream) {
		UnlockUrlCacheEntryFileW(url, 0);
		give_back(url);
		return NULL;
	}
	stream->magic = STREAM_MAGIC;
	stream->file = file;
	stream->url = url;
	return stream;
}

HANDLE WINAPI RetrieveUrlCacheEntryStreamW(LPCWSTR url, INTERNET_CACHE_ENTRY_INFOW *entry, DWORD *size, BOOL random, DWORD reserved)
{
	return open_stream(copy_text(url), entry, size, TRUE);
}

HANDLE WINAPI RetrieveUrlCacheEntryStreamA(LPCSTR url, INTERNET_CACHE_ENTRY_INFOA *entry, DWORD *size, BOOL random, DWORD reserved)
{
	return open_stream(widen(url), entry, size, FALSE);
}

BOOL WINAPI ReadUrlCacheEntryStream(HANDLE handle, DWORD place, LPVOID buffer, DWORD *size, DWORD reserved)
{
	const struct stream *stream = handle;
	if (!stream || stream->magic != STREAM_MAGIC)
		return fail(ERROR_INVALID_HANDLE);
	if (!size || !buffer)
		return fail(ERROR_INVALID_PARAMETER);
	if (SetFilePointer(stream->file, place, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER)
		return FALSE;
	return ReadFile(stream->file, buffer, *size, size, NULL);
}

BOOL WINAPI UnlockUrlCacheEntryStream(HANDLE handle, DWORD reserved)
{
	struct stream *stream = handle;
	if (!stream || stream->magic != STREAM_MAGIC)
		return fail(ERROR_INVALID_HANDLE);
	stream->magic = 0;
	CloseHandle(stream->file);
	UnlockUrlCacheEntryFileW(stream->url, 0);
	give_back(stream->url);
	give_back(stream);
	return TRUE;
}

/* ---- looking through the cache ---- */

#define SEARCH_MAGIC 0x68637273u

/* The addresses found when the search began; one that went since is passed over. */
struct search {
	DWORD magic, count, at;
	WCHAR **urls;
	GROUPID *ids;
};

static BOOL wanted(const struct cache_entry *entry, const WCHAR *pattern, DWORD filter, GROUPID group)
{
	BOOL grouped = !group;
	if (entry->doomed)
		return FALSE;
	for (DWORD index = 0; index < ENTRY_GROUPS; ++index)
		grouped |= group && entry->groups[index] == group;
	if (!grouped || (filter && !(entry->type & filter)))
		return FALSE;
	if (pattern && starts_with(pattern, L"cookie:"))
		return (entry->type & COOKIE_CACHE_ENTRY) != 0;
	if (pattern && starts_with(pattern, L"visited:"))
		return (entry->type & URLHISTORY_CACHE_ENTRY) != 0;
	return pattern ? !(entry->type & (COOKIE_CACHE_ENTRY | URLHISTORY_CACHE_ENTRY)) : TRUE;
}

static BOOL next_entry(HANDLE handle, void *buffer, DWORD *size, BOOL wide)
{
	struct search *search = handle;
	if (!search || search->magic != SEARCH_MAGIC || !search->urls)
		return fail(ERROR_INVALID_HANDLE);
	if (!size)
		return fail(ERROR_INVALID_PARAMETER);
	while (search->at < search->count) {
		if (get_entry(search->urls[search->at], buffer, size, FALSE, wide)) {
			++search->at;
			return TRUE;
		}
		/* An entry that needs more room is given again. */
		if (GetLastError() != ERROR_FILE_NOT_FOUND)
			return FALSE;
		++search->at;
	}
	return fail(ERROR_NO_MORE_ITEMS);
}

static HANDLE find_first(const WCHAR *pattern, DWORD filter, GROUPID group, void *buffer, DWORD *size, BOOL wide)
{
	struct search *search = take(sizeof *search);
	DWORD count = 0;
	if (!search)
		return NULL;
	open_index();
	for (const struct cache_entry *entry = first_entry(); entry; entry = entry->next)
		count += wanted(entry, pattern, filter, group);
	search->magic = SEARCH_MAGIC;
	search->urls = take((count + 1) * sizeof *search->urls);
	for (const struct cache_entry *entry = first_entry(); entry && search->urls; entry = entry->next)
		if (wanted(entry, pattern, filter, group))
			search->urls[search->count++] = copy_text(entry->url);
	close_index(FALSE);
	if (next_entry(search, buffer, size, wide))
		return search;
	count = GetLastError();
	FindCloseUrlCache(search);
	SetLastError(count);
	return NULL;
}

HANDLE WINAPI FindFirstUrlCacheEntryW(LPCWSTR pattern, INTERNET_CACHE_ENTRY_INFOW *entry, DWORD *size) { return find_first(pattern, 0, 0, entry, size, TRUE); }

HANDLE WINAPI FindFirstUrlCacheEntryA(LPCSTR pattern, INTERNET_CACHE_ENTRY_INFOA *entry, DWORD *size)
{
	WCHAR *wide = widen(pattern);
	const HANDLE found = find_first(wide, 0, 0, entry, size, FALSE);
	give_back(wide);
	return found;
}

HANDLE WINAPI FindFirstUrlCacheEntryExW(LPCWSTR pattern, DWORD flags, DWORD filter, GROUPID group, INTERNET_CACHE_ENTRY_INFOW *entry, DWORD *size,
	LPVOID attributes, DWORD *attributes_size, LPVOID reserved)
{
	return find_first(pattern, filter, group, entry, size, TRUE);
}

HANDLE WINAPI FindFirstUrlCacheEntryExA(LPCSTR pattern, DWORD flags, DWORD filter, GROUPID group, INTERNET_CACHE_ENTRY_INFOA *entry, DWORD *size,
	LPVOID attributes, DWORD *attributes_size, LPVOID reserved)
{
	WCHAR *wide = widen(pattern);
	const HANDLE found = find_first(wide, filter, group, entry, size, FALSE);
	give_back(wide);
	return found;
}

BOOL WINAPI FindNextUrlCacheEntryW(HANDLE search, INTERNET_CACHE_ENTRY_INFOW *entry, DWORD *size) { return next_entry(search, entry, size, TRUE); }
BOOL WINAPI FindNextUrlCacheEntryA(HANDLE search, INTERNET_CACHE_ENTRY_INFOA *entry, DWORD *size) { return next_entry(search, entry, size, FALSE); }

BOOL WINAPI FindNextUrlCacheEntryExW(HANDLE search, INTERNET_CACHE_ENTRY_INFOW *entry, DWORD *size, LPVOID attributes, DWORD *attributes_size, LPVOID reserved)
{
	return next_entry(search, entry, size, TRUE);
}

BOOL WINAPI FindNextUrlCacheEntryExA(HANDLE search, INTERNET_CACHE_ENTRY_INFOA *entry, DWORD *size, LPVOID attributes, DWORD *attributes_size, LPVOID reserved)
{
	return next_entry(search, entry, size, FALSE);
}

BOOL WINAPI FindCloseUrlCache(HANDLE handle)
{
	struct search *search = handle;
	if (!search || search->magic != SEARCH_MAGIC)
		return fail(ERROR_INVALID_HANDLE);
	search->magic = 0;
	for (DWORD index = 0; search->urls && index < search->count; ++index)
		give_back(search->urls[index]);
	give_back(search->urls);
	give_back(search->ids);
	give_back(search);
	return TRUE;
}

/* ---- groups ---- */

static struct cache_group *find_group(GROUPID id)
{
	struct cache_group *group = *first_group();
	while (group && group->id != id)
		group = group->next;
	return group;
}

GROUPID WINAPI CreateUrlCacheGroup(DWORD flags, LPVOID reserved)
{
	struct cache_group *group = take(sizeof *group);
	LARGE_INTEGER count;
	FILETIME now;
	if (!group)
		return fail(ERROR_NOT_ENOUGH_MEMORY);
	QueryPerformanceCounter(&count);
	GetSystemTimeAsFileTime(&now);
	open_index();
	/* The first hexadecimal digits of a group's number say that a program made it. */
	do
		group->id = 0x1000000000000000ull | (((ULONGLONG)now.dwHighDateTime << 32 | now.dwLowDateTime) + count.QuadPart++) % 0x0fffffffffffffffull;
	while (find_group(group->id));
	group->about.dwGroupSize = sizeof group->about;
	group->about.dwGroupFlags = flags & CACHEGROUP_FLAG_NONPURGEABLE;
	group->about.dwGroupType = CACHEGROUP_TYPE_INVALID;
	group->about.dwDiskQuota = 10240;
	group->next = *first_group();
	*first_group() = group;
	close_index(TRUE);
	return group->id;
}

BOOL WINAPI DeleteUrlCacheGroup(GROUPID id, DWORD flags, LPVOID reserved)
{
	struct cache_group **at;
	BOOL found = FALSE;
	open_index();
	for (at = first_group(); *at && !found; at = found ? at : &(*at)->next)
		if ((*at)->id == id) {
			struct cache_group *const group = *at;
			*at = group->next;
			give_back(group);
			found = TRUE;
		}
	for (struct cache_entry *entry = first_entry(), *next; found && entry; entry = next) {
		BOOL member = FALSE;
		next = entry->next;
		for (DWORD index = 0; index < ENTRY_GROUPS; ++index)
			if (entry->groups[index] == id) {
				entry->groups[index] = 0;
				member = TRUE;
			}
		if (member && (flags & CACHEGROUP_FLAG_FLUSHURL_ONDELETE) && !entry->uses)
			remove_entry(entry);
	}
	close_index(found);
	return found ? TRUE : fail(ERROR_FILE_NOT_FOUND);
}

BOOL WINAPI SetUrlCacheEntryGroupW(LPCWSTR url, DWORD flags, GROUPID id, LPBYTE attributes, DWORD size, LPVOID reserved)
{
	struct cache_entry *entry;
	BOOL done = FALSE;
	if (!url || attributes || size || reserved)
		return fail(ERROR_INVALID_PARAMETER);
	open_index();
	entry = find_entry(url);
	if (!entry || !find_group(id)) {
		SetLastError(ERROR_FILE_NOT_FOUND);
	} else {
		for (DWORD index = 0; index < ENTRY_GROUPS; ++index)
			if (entry->groups[index] == id) {
				if (flags == INTERNET_CACHE_GROUP_REMOVE)
					entry->groups[index] = 0;
				done = TRUE;
			}
		for (DWORD index = 0; !done && flags != INTERNET_CACHE_GROUP_REMOVE && index < ENTRY_GROUPS; ++index)
			if (!entry->groups[index]) {
				entry->groups[index] = id;
				done = TRUE;
			}
		if (!done)
			SetLastError(flags == INTERNET_CACHE_GROUP_REMOVE ? ERROR_FILE_NOT_FOUND : ERROR_NOT_ENOUGH_QUOTA);
	}
	close_index(done);
	return done;
}

BOOL WINAPI SetUrlCacheEntryGroupA(LPCSTR url, DWORD flags, GROUPID id, LPBYTE attributes, DWORD size, LPVOID reserved)
{
	WCHAR *wide = widen(url);
	const BOOL done = SetUrlCacheEntryGroupW(wide, flags, id, attributes, size, reserved);
	give_back(wide);
	return done;
}

BOOL WINAPI SetUrlCacheEntryGroup(LPCSTR url, DWORD flags, GROUPID id, LPBYTE attributes, DWORD size, LPVOID reserved)
{
	return SetUrlCacheEntryGroupA(url, flags, id, attributes, size, reserved);
}

BOOL WINAPI GetUrlCacheGroupAttributeW(GROUPID id, DWORD flags, DWORD fields, INTERNET_CACHE_GROUP_INFOW *out, DWORD *size, LPVOID reserved)
{
	const struct cache_group *group;
	if (!out || !size)
		return fail(ERROR_INVALID_PARAMETER);
	if (*size < sizeof *out) {
		*size = sizeof *out;
		return fail(ERROR_INSUFFICIENT_BUFFER);
	}
	open_index();
	group = find_group(id);
	if (group) {
		*out = group->about;
		*size = sizeof *out;
	}
	close_index(FALSE);
	return group ? TRUE : fail(ERROR_FILE_NOT_FOUND);
}

BOOL WINAPI GetUrlCacheGroupAttributeA(GROUPID id, DWORD flags, DWORD fields, INTERNET_CACHE_GROUP_INFOA *out, DWORD *size, LPVOID reserved)
{
	INTERNET_CACHE_GROUP_INFOW wide;
	DWORD wide_size = sizeof wide;
	if (!out || !size)
		return fail(ERROR_INVALID_PARAMETER);
	if (*size < sizeof *out) {
		*size = sizeof *out;
		return fail(ERROR_INSUFFICIENT_BUFFER);
	}
	if (!GetUrlCacheGroupAttributeW(id, flags, fields, &wide, &wide_size, reserved))
		return FALSE;
	memcpy(out, &wide, offsetof(INTERNET_CACHE_GROUP_INFOA, szGroupName));
	out->dwGroupSize = sizeof *out;
	WideCharToMultiByte(CP_ACP, 0, wide.szGroupName, -1, out->szGroupName, sizeof out->szGroupName, NULL, NULL);
	*size = sizeof *out;
	return TRUE;
}

BOOL WINAPI SetUrlCacheGroupAttributeW(GROUPID id, DWORD flags, DWORD fields, INTERNET_CACHE_GROUP_INFOW *in, LPVOID reserved)
{
	struct cache_group *group;
	if (!in)
		return fail(ERROR_INVALID_PARAMETER);
	open_index();
	group = find_group(id);
	if (group) {
		if (fields & CACHEGROUP_ATTRIBUTE_FLAG)
			group->about.dwGroupFlags = in->dwGroupFlags;
		if (fields & CACHEGROUP_ATTRIBUTE_TYPE)
			group->about.dwGroupType = in->dwGroupType;
		if (fields & CACHEGROUP_ATTRIBUTE_QUOTA)
			group->about.dwDiskQuota = in->dwDiskQuota;
		if (fields & CACHEGROUP_ATTRIBUTE_GROUPNAME)
			memcpy(group->about.szGroupName, in->szGroupName, sizeof in->szGroupName);
		if (fields & CACHEGROUP_ATTRIBUTE_STORAGE)
			memcpy(group->about.dwOwnerStorage, in->dwOwnerStorage, sizeof in->dwOwnerStorage);
	}
	close_index(group != NULL);
	return group ? TRUE : fail(ERROR_FILE_NOT_FOUND);
}

BOOL WINAPI SetUrlCacheGroupAttributeA(GROUPID id, DWORD flags, DWORD fields, INTERNET_CACHE_GROUP_INFOA *in, LPVOID reserved)
{
	INTERNET_CACHE_GROUP_INFOW wide;
	if (!in)
		return fail(ERROR_INVALID_PARAMETER);
	memset(&wide, 0, sizeof wide);
	memcpy(&wide, in, offsetof(INTERNET_CACHE_GROUP_INFOA, szGroupName));
	MultiByteToWideChar(CP_ACP, 0, in->szGroupName, -1, wide.szGroupName, ARRAYSIZE(wide.szGroupName) - 1);
	return SetUrlCacheGroupAttributeW(id, flags, fields, &wide, reserved);
}

BOOL WINAPI FindNextUrlCacheGroup(HANDLE handle, GROUPID *id, LPVOID reserved)
{
	struct search *search = handle;
	if (!search || search->magic != SEARCH_MAGIC || !search->ids)
		return fail(ERROR_INVALID_HANDLE);
	if (!id)
		return fail(ERROR_INVALID_PARAMETER);
	if (search->at == search->count)
		return fail(ERROR_FILE_NOT_FOUND);
	*id = search->ids[search->at++];
	return TRUE;
}

HANDLE WINAPI FindFirstUrlCacheGroup(DWORD flags, DWORD filter, LPVOID condition, DWORD condition_size, GROUPID *id, LPVOID reserved)
{
	struct search *search = take(sizeof *search);
	DWORD count = 1;
	if (!search)
		return NULL;
	open_index();
	for (const struct cache_group *group = *first_group(); group; group = group->next)
		++count;
	search->magic = SEARCH_MAGIC;
	search->ids = take(count * sizeof *search->ids);
	for (const struct cache_group *group = *first_group(); group && search->ids; group = group->next)
		search->ids[search->count++] = group->id;
	close_index(FALSE);
	if (FindNextUrlCacheGroup(search, id, NULL))
		return search;
	count = GetLastError();
	FindCloseUrlCache(search);
	SetLastError(count);
	return NULL;
}
