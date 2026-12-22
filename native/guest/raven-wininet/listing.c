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
