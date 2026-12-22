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
