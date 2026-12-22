/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "ftp.h"
#include <shlwapi.h>

/* The lists of files FTP servers send, which have no form of their own: most look like "ls -l", some like "dir". */

struct listing *read_listing(struct handle *transfer, const WCHAR *pattern, DWORD *error)
{
	struct listing *listing = take(sizeof *listing);
	*error = listing ? 0 : ERROR_NOT_ENOUGH_MEMORY;
	while (!*error) {
		BYTE part[4096];
		DWORD got = 0;
		*error = ftp_read(transfer, part, sizeof part, &got);
		if (!*error && !got)
			break;
		if (!*error && !add_bytes(&listing->lines, part, got))
			*error = ERROR_NOT_ENOUGH_MEMORY;
	}
	if (*error && listing) {
		clear_bytes(&listing->lines);
		give_back(listing);
		return NULL;
	}
	if (listing) {
		listing->pattern = copy_text(pattern);
		GetSystemTime(&listing->now);
	}
	return listing;
}

static BOOL blank(WCHAR character) { return character == L' ' || character == L'\t'; }
static BOOL digit(WCHAR character) { return character >= L'0' && character <= L'9'; }

static const WCHAR *next_word(const WCHAR *at)
{
	while (*at && !blank(*at))
		++at;
	while (blank(*at))
		++at;
	return at;
}

static WORD month_number(const WCHAR *word)
{
	static const WCHAR months[12][4] = {L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun", L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"};
	for (WORD index = 0; index < 12; ++index)
		if (starts_with(word, months[index]) && blank(word[3]))
			return index + 1;
	return 0;
}

static void put_size(WIN32_FIND_DATAW *out, ULONGLONG size)
{
	out->nFileSizeLow = (DWORD)size;
	out->nFileSizeHigh = (DWORD)(size >> 32);
}

/* "drwxr-xr-x  2 user group  4096 Jan  5 12:30 name": the size is the word before the month, whatever stands before that. */
static const WCHAR *read_unix(const WCHAR *line, const SYSTEMTIME *now, WIN32_FIND_DATAW *out)
{
	SYSTEMTIME time = {0};
	const WCHAR *before = line, *at = next_word(line);
	if (*line != L'd' && *line != L'l' && *line != L'-')
		return NULL;
	while (*at && !((time.wMonth = month_number(at)) && digit(*before) && digit(*next_word(at)))) {
		before = at;
		at = next_word(at);
	}
	if (!*at)
		return NULL;
	put_size(out, read_number(before));
	at = next_word(at);
	time.wDay = (WORD)read_number(at);
	at = next_word(at);
	if (find_character(at, L':') && find_character(at, L':') < next_word(at)) {
		time.wHour = (WORD)read_number(at);
		time.wMinute = (WORD)read_number(find_character(at, L':') + 1);
		/* A time instead of the year stands for the last twelve months; a day ahead is the server's clock. */
		time.wYear = time.wMonth * 32 + time.wDay > now->wMonth * 32 + now->wDay + 1 ? now->wYear - 1 : now->wYear;
	} else {
		time.wYear = (WORD)read_number(at);
	}
	SystemTimeToFileTime(&time, &out->ftLastWriteTime);
	out->dwFileAttributes = *line == L'd' ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
	/* One space comes before the name, which may start with others. */
	while (*at && !blank(*at))
		++at;
	return *at ? at + 1 : NULL;
}

/* "01-05-24  12:30PM       <DIR>          name" */
static const WCHAR *read_dos(const WCHAR *line, WIN32_FIND_DATAW *out)
{
	SYSTEMTIME time = {0};
	const WCHAR *at = line;
	if (!digit(line[0]) || !digit(line[1]) || line[2] != L'-' || !digit(line[3]) || !digit(line[4]) || line[5] != L'-')
		return NULL;
	time.wMonth = (WORD)read_number(line);
	time.wDay = (WORD)read_number(line + 3);
	time.wYear = (WORD)read_number(line + 6);
	if (time.wYear < 100)
		time.wYear += time.wYear < 70 ? 2000 : 1900;
	at = next_word(at);
	time.wHour = (WORD)read_number(at);
	if (find_character(at, L':'))
		time.wMinute = (WORD)read_number(find_character(at, L':') + 1);
	for (; *at && !blank(*at); ++at) {
		if ((*at == L'P' || *at == L'p') && time.wHour < 12)
			time.wHour += 12;
		else if ((*at == L'A' || *at == L'a') && time.wHour == 12)
			time.wHour = 0;
	}
	SystemTimeToFileTime(&time, &out->ftLastWriteTime);
	at = next_word(at);
	out->dwFileAttributes = *at == L'<' ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
	if (digit(*at))
		put_size(out, read_number(at));
	at = next_word(at);
	return *at ? at : NULL;
}

static BOOL read_entry(struct listing *listing, WCHAR *line, WIN32_FIND_DATAW *out)
{
	const WCHAR *name;
	WCHAR *end;
	memset(out, 0, sizeof *out);
	name = read_unix(line, &listing->now, out);
	if (!name)
		name = read_dos(line, out);
	if (!name || !lstrcmpW(name, L".") || !lstrcmpW(name, L".."))
		return FALSE;
	if (*line == L'l' && (end = StrStrW(name, L" -> ")))
		*end = 0;
	if (lstrlenW(name) >= MAX_PATH || (listing->pattern && !PathMatchSpecW(name, listing->pattern)))
		return FALSE;
	memcpy(out->cFileName, name, (lstrlenW(name) + 1) * sizeof(WCHAR));
	return TRUE;
}

/* The next file of a listing; false at its end. */
BOOL ftp_next(struct handle *handle, WIN32_FIND_DATAW *out)
{
	struct listing *const listing = handle->listing;
	while (listing && listing->lines.length) {
		const char *const start = (const char *)listing->lines.data + listing->lines.start;
		SIZE_T length = 0, whole;
		WCHAR *line;
		BOOL found;
		while (length < listing->lines.length && start[length] != '\n')
			++length;
		whole = length < listing->lines.length ? length + 1 : length;
		if (length && start[length - 1] == '\r')
			--length;
		line = length ? widen_part(start, (DWORD)length) : NULL;
		found = line && read_entry(listing, line, out);
		give_back(line);
		listing->lines.start += whole;
		listing->lines.length -= whole;
		if (found)
			return TRUE;
	}
	return FALSE;
}
