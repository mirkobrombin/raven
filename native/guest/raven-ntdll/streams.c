/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: kernel32's calls for the streams of a file. The volumes here keep one stream for each file, its data. */
#include "ntdll_private.h"

/* The handle is that of a search for the file itself, which FindClose ends like any other. */
NATIVE(HANDLE) FindFirstStreamW(const WCHAR *path, STREAM_INFO_LEVELS level, void *result, DWORD flags)
{
	WIN32_FILE_ATTRIBUTE_DATA about;
	WIN32_FIND_DATAW found;
	WIN32_FIND_STREAM_DATA *stream = result;
	if (level != FindStreamInfoStandard || flags || !result) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return INVALID_HANDLE_VALUE;
	}
	if (!GetFileAttributesExW(path, GetFileExInfoStandard, &about))
		return INVALID_HANDLE_VALUE;
	if (about.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
		SetLastError(ERROR_HANDLE_EOF);
		return INVALID_HANDLE_VALUE;
	}
	const HANDLE search = FindFirstFileW(path, &found);
	if (search != INVALID_HANDLE_VALUE) {
		stream->StreamSize.LowPart = about.nFileSizeLow;
		stream->StreamSize.HighPart = (LONG)about.nFileSizeHigh;
		lstrcpyW(stream->cStreamName, L"::$DATA");
	}
	return search;
}

NATIVE(BOOL) FindNextStreamW(HANDLE search, void *result)
{
	SetLastError(search && search != INVALID_HANDLE_VALUE && result ? ERROR_HANDLE_EOF : ERROR_INVALID_HANDLE);
	return FALSE;
}

enum { header_size = offsetof(WIN32_STREAM_ID, cStreamName) };

/* How far a backup has come: into the header of the stream, then into its data. */
typedef struct {
	BYTE header[header_size];
	DWORD done;
	ULONGLONG left;
} backup;

static BOOL end_backup(void **context)
{
	release(*context);
	*context = NULL;
	return TRUE;
}

static backup *backup_of(void **context)
{
	if (!*context && !(*context = allocate(sizeof(backup))))
		SetLastError(ERROR_NOT_ENOUGH_MEMORY);
	return *context;
}
